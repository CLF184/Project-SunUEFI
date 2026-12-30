#!/usr/bin/env python3
"""Convert an AuxiliaryOS release APK to its EFI kernel or a boot image to SUNUEFI-AUXv2."""

import hashlib
import io
import re
import shutil
import struct
import subprocess
import tempfile
import zipfile
import zlib
from pathlib import Path

PAGE = 2048
V0_HEADER = 1632
LOW_BUDGET = 64 * 1024 * 1024
MAX_KERNEL = 64 * 1024 * 1024
MAX_ZSTD = 64 * 1024 * 1024
MAX_RAMDISK = 16 * 1024 * 1024
MAX_DTB = 0x1F0000
AUX_HEADER = 4096
AUX_ALIGN = 4096
AUX_MAGIC = b"SUNUEFI-AUXv1\0"
APK_KERNEL_MEMBER = "assets/builtin/kernel.zst"
APK_MANIFEST_MEMBER = "assets/asset-manifest.txt"


def align(value, page=PAGE):
    return (value + page - 1) // page * page


def fdt_bytes(blob):
    if len(blob) < 40:
        raise ValueError("AuxiliaryOS appended DTB is truncated")
    magic, total = struct.unpack_from(">II", blob)
    if magic != 0xD00DFEED or total != len(blob):
        raise ValueError("AuxiliaryOS appended DTB is not one complete tree")


def _zstd_decompress(data):
    if len(data) > MAX_ZSTD:
        raise ValueError("AuxiliaryOS kernel.zst exceeds the compressed kernel limit")

    try:
        from compression import zstd as zstd_module
    except ImportError:
        zstd_module = None
    if zstd_module is not None:
        info = zstd_module.get_frame_info(data)
        size = info.decompressed_size
        if size < 0 or size > MAX_KERNEL:
            raise ValueError("AuxiliaryOS kernel.zst has an invalid decompressed size")
        decompressor = zstd_module.ZstdDecompressor()
        output = decompressor.decompress(data, max_length=size + 1)
        if len(output) != size or len(output) > MAX_KERNEL or not decompressor.eof or decompressor.unused_data:
            raise ValueError("AuxiliaryOS kernel.zst is incomplete or exceeds the kernel limit")
        return output

    try:
        import zstandard as zstd_module
    except ImportError:
        zstd_module = None
    if zstd_module is not None:
        try:
            with zstd_module.ZstdDecompressor().stream_reader(
                io.BytesIO(data), read_across_frames=False
            ) as reader:
                output = reader.read(MAX_KERNEL + 1)
        except zstd_module.ZstdError as error:
            raise ValueError("AuxiliaryOS kernel.zst cannot be decompressed") from error
        if len(output) > MAX_KERNEL:
            raise ValueError("AuxiliaryOS kernel.zst exceeds the kernel limit")
        return output

    executable = shutil.which("zstd")
    if executable is None:
        raise ValueError("zstd is required to read an AuxiliaryOS release APK")
    result = subprocess.run(
        [executable, "-q", "-d", "-c"],
        input=data,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if result.returncode != 0:
        raise ValueError("AuxiliaryOS kernel.zst cannot be decompressed")
    if len(result.stdout) > MAX_KERNEL:
        raise ValueError("AuxiliaryOS kernel.zst exceeds the kernel limit")
    return result.stdout


def _manifest_digest(manifest, name):
    for line in manifest.splitlines():
        fields = line.split()
        if len(fields) >= 2 and fields[0] == name:
            digest = fields[1].lower()
            if re.fullmatch(r"[0-9a-f]{64}", digest) is None:
                raise ValueError("APK asset manifest contains an invalid SHA-256 digest")
            return digest
    raise ValueError("APK asset manifest is missing " + name)


def _kernel_placement(kernel):
    if len(kernel) < 64 or kernel[56:60] not in (b"ARMd", b"ARM\x64"):
        raise ValueError("AuxiliaryOS kernel is not an AArch64 Image")
    kernel_offset, kernel_span = struct.unpack_from("<QQ", kernel, 8)
    if kernel_offset % 4096 or kernel_span < len(kernel) or kernel_span > 0x10000000:
        raise ValueError("Unsupported AuxiliaryOS kernel placement or span")
    return kernel_offset, kernel_span


def _validate_efi_image(kernel):
    if len(kernel) < 4096 or kernel[:2] != b"MZ":
        raise ValueError("APK kernel is not a UEFI PE image")
    pe_offset = struct.unpack_from("<I", kernel, 0x3C)[0]
    if pe_offset + 94 > len(kernel) or kernel[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise ValueError("APK kernel has no valid PE header")
    machine = struct.unpack_from("<H", kernel, pe_offset + 4)[0]
    optional = pe_offset + 24
    magic = struct.unpack_from("<H", kernel, optional)[0]
    subsystem = struct.unpack_from("<H", kernel, optional + 68)[0]
    if machine != 0xAA64 or magic != 0x20B or subsystem != 10:
        raise ValueError("APK kernel is not an AArch64 UEFI application")


def _compact_apk(data):
    try:
        archive = zipfile.ZipFile(io.BytesIO(data))
    except zipfile.BadZipFile as error:
        raise ValueError("Source is not a valid AuxiliaryOS APK") from error
    with archive:
        names = archive.namelist()
        for member in (APK_MANIFEST_MEMBER, APK_KERNEL_MEMBER):
            if names.count(member) != 1:
                raise ValueError("APK is missing one unique " + member)
        compressed_size = archive.getinfo(APK_KERNEL_MEMBER).file_size
        if compressed_size <= 0 or compressed_size > MAX_ZSTD:
            raise ValueError("AuxiliaryOS kernel.zst exceeds the compressed kernel limit")
        manifest = archive.read(APK_MANIFEST_MEMBER).decode("utf-8")
        kernel_zst = archive.read(APK_KERNEL_MEMBER)

    expected_zst = _manifest_digest(manifest, "builtin/kernel.zst")
    expected_kernel = _manifest_digest(manifest, "builtin/kernel")
    if hashlib.sha256(kernel_zst).hexdigest() != expected_zst:
        raise ValueError("APK kernel.zst does not match its asset manifest")
    kernel = _zstd_decompress(kernel_zst)
    if hashlib.sha256(kernel).hexdigest() != expected_kernel:
        raise ValueError("Decompressed APK kernel does not match its asset manifest")
    _validate_efi_image(kernel)
    return kernel, {
        "format": "PE32+ AArch64 EFI application",
        "source_kind": "apk",
        "direct_efi": True,
        "single_file": True,
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "source_bytes": len(data),
        "kernel_bytes": len(kernel),
        "kernel_packed_bytes": len(kernel),
        "kernel_packed_sha256": hashlib.sha256(kernel).hexdigest(),
        "payload_bytes": len(kernel),
        "payload_sha256": hashlib.sha256(kernel).hexdigest(),
        "compression": "none",
        "full_auxiliaryos": True,
    }


def _compact_boot(data):
    if len(data) < V0_HEADER or data[:8] != b"ANDROID!":
        raise ValueError("Source is not an Android boot image")
    kernel_size, kernel_addr, ramdisk_size, ramdisk_addr, second_size = struct.unpack_from(
        "<5I", data, 8
    )
    second_addr, tags_addr, page, version, os_version = struct.unpack_from("<5I", data, 28)
    if version != 0 or second_size != 0 or page != PAGE:
        raise ValueError("Only the Piano AuxiliaryOS Android boot v0 layout is accepted")
    kernel_end = page + kernel_size
    ramdisk_start = align(kernel_end, page)
    if ramdisk_start > len(data) or ramdisk_size > len(data) - ramdisk_start:
        raise ValueError("AuxiliaryOS kernel or ramdisk exceeds the source image")
    kernel_gzip = data[page:kernel_end]
    decoder = zlib.decompressobj(wbits=31)
    kernel = decoder.decompress(kernel_gzip, MAX_KERNEL + 1)
    if len(kernel) > MAX_KERNEL or not decoder.eof:
        raise ValueError("AuxiliaryOS gzip kernel is incomplete or exceeds the kernel limit")
    dtb = decoder.unused_data
    kernel_offset, kernel_span = _kernel_placement(kernel)
    if len(dtb) > MAX_DTB:
        raise ValueError("AuxiliaryOS appended DTB exceeds the loader limit")
    fdt_bytes(dtb)
    if ramdisk_size > MAX_RAMDISK:
        raise ValueError("AuxiliaryOS ramdisk exceeds the loader limit")
    ramdisk = data[ramdisk_start:ramdisk_start + ramdisk_size]
    if ramdisk and ramdisk[:6] not in (b"070701", b"070702"):
        raise ValueError("AuxiliaryOS ramdisk is not a raw cpio archive")

    # The ESP has enough room for the raw Image. Keeping it uncompressed lets
    # the loader copy it directly; no LZMA encoder ships in the tools.
    packed_data = kernel

    packed_offset = AUX_HEADER
    ramdisk_offset = align(packed_offset + len(packed_data), AUX_ALIGN)
    dtb_offset = align(ramdisk_offset + len(ramdisk), AUX_ALIGN)
    body = bytearray(dtb_offset + len(dtb))
    body[packed_offset:packed_offset + len(packed_data)] = packed_data
    body[ramdisk_offset:ramdisk_offset + len(ramdisk)] = ramdisk
    body[dtb_offset:dtb_offset + len(dtb)] = dtb

    header = body[:AUX_HEADER]
    header[:16] = AUX_MAGIC.ljust(16, b"\0")
    struct.pack_into(
        "<IIQQQQQQQQIIII",
        header,
        16,
        2,
        AUX_HEADER,
        len(kernel),
        len(packed_data),
        ramdisk_offset,
        len(ramdisk),
        dtb_offset,
        len(dtb),
        kernel_offset,
        kernel_span,
        kernel_addr,
        ramdisk_addr,
        tags_addr,
        page,
    )
    header[104:136] = hashlib.sha256(kernel).digest()
    header[136:168] = hashlib.sha256(packed_data).digest()
    header[168:200] = hashlib.sha256(ramdisk).digest()
    header[200:232] = hashlib.sha256(dtb).digest()
    header[232:264] = hashlib.sha256(data).digest()
    cmdline = data[64:576].split(b"\0", 1)[0]
    extra_cmdline = data[608:1632].split(b"\0", 1)[0]
    reboot_options = (b"panic=", b"reboot_timeout=", b"panic_reboot_reason=", b"reboot_timeout_reason=")
    tokens = re.findall(rb'(?:[^\s"]|"[^"]*(?:"|$))+', cmdline + b" " + extra_cmdline)
    options = (token for token in tokens if not token.startswith(reboot_options))
    # AuxOS processes options in order, including those after a quoted space.
    combined_cmdline = b" ".join((*options, b"panic=0", b"reboot_timeout=0"))
    if not ramdisk:
        combined_cmdline = (cmdline + b" " + extra_cmdline).strip()
    if len(combined_cmdline) >= 1536:
        raise ValueError("AuxiliaryOS command line exceeds payload header")
    header[264:264 + len(combined_cmdline)] = combined_cmdline
    body[:AUX_HEADER] = header
    return bytes(body), {
        "format": "SUNUEFI-AUXv2",
        "source_kind": "boot-v0",
        "direct_efi": False,
        "single_file": False,
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "source_bytes": len(data),
        "kernel_bytes": len(kernel),
        "kernel_packed_bytes": len(packed_data),
        "kernel_packed_sha256": hashlib.sha256(packed_data).hexdigest(),
        "kernel_offset": kernel_offset,
        "kernel_span": kernel_span,
        "kernel_address": kernel_addr,
        "ramdisk_bytes": len(ramdisk),
        "ramdisk_offset": ramdisk_offset,
        "ramdisk_sha256": hashlib.sha256(ramdisk).hexdigest(),
        "dtb_bytes": len(dtb),
        "dtb_offset": dtb_offset,
        "dtb_sha256": hashlib.sha256(dtb).hexdigest(),
        "payload_bytes": len(body),
        "payload_sha256": hashlib.sha256(body).hexdigest(),
        "compression": "none",
        "full_auxiliaryos": True,
    }


def compact(source):
    data = source.read_bytes()
    if data[:4] in (b"PK\x03\x04", b"PK\x05\x06", b"PK\x07\x08"):
        return _compact_apk(data)
    return _compact_boot(data)


def compact_embedded(source, compressor):
    """Build the LZMA SUNUEFI-AUXv1 payload embedded in the product BOOT APPv2."""
    data = source.read_bytes()
    if len(data) < V0_HEADER or data[:8] != b"ANDROID!":
        raise ValueError("Source is not an Android boot image")
    kernel_size, kernel_addr, ramdisk_size, ramdisk_addr, second_size = struct.unpack_from(
        "<5I", data, 8
    )
    second_addr, tags_addr, page, version, os_version = struct.unpack_from("<5I", data, 28)
    if version != 0 or second_size != 0 or page != PAGE:
        raise ValueError("Only the Piano AuxiliaryOS Android boot v0 layout is accepted")
    kernel_end = page + kernel_size
    ramdisk_start = align(kernel_end, page)
    if ramdisk_start > len(data) or ramdisk_size > len(data) - ramdisk_start:
        raise ValueError("AuxiliaryOS kernel or ramdisk exceeds the source image")
    compressed = data[page:kernel_end]
    decoder = zlib.decompressobj(wbits=31)
    kernel = decoder.decompress(compressed, MAX_KERNEL + 1) + decoder.flush()
    if len(kernel) > MAX_KERNEL or not decoder.eof:
        raise ValueError("AuxiliaryOS gzip kernel is incomplete or exceeds the kernel limit")
    dtb = decoder.unused_data
    if len(dtb) < 40 or len(dtb) > MAX_DTB:
        raise ValueError("AuxiliaryOS appended DTB exceeds the loader limit")
    fdt_bytes(dtb)
    if len(kernel) < 64 or kernel[56:60] not in (b"ARMd", b"ARM\x64"):
        raise ValueError("AuxiliaryOS kernel is not an AArch64 Image")
    kernel_offset, kernel_span = struct.unpack_from("<QQ", kernel, 8)
    if kernel_offset % 4096 or kernel_span < len(kernel) or kernel_span > 0x10000000:
        raise ValueError("Unsupported AuxiliaryOS kernel placement or span")
    if ramdisk_size > MAX_RAMDISK:
        raise ValueError("AuxiliaryOS ramdisk exceeds the loader limit")
    ramdisk = data[ramdisk_start:ramdisk_start + ramdisk_size]
    if ramdisk and ramdisk[:6] not in (b"070701", b"070702"):
        raise ValueError("AuxiliaryOS ramdisk is not a raw cpio archive")

    with tempfile.TemporaryDirectory(prefix="auxos-lzma-") as temp:
        temp = Path(temp)
        raw = temp / "kernel.raw"
        packed = temp / "kernel.lzma"
        raw.write_bytes(kernel)
        result = subprocess.run(
            [str(compressor), "-e", "-o", str(packed), str(raw)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
            check=False,
        )
        if result.returncode != 0:
            raise ValueError(
                "AuxOS LZMA compression failed: "
                + result.stderr.decode(errors="replace").strip()
            )
        packed_data = packed.read_bytes()
    if len(packed_data) < 13 or len(packed_data) >= len(kernel):
        raise ValueError("Unexpected LZMA output size")

    packed_offset = AUX_HEADER
    ramdisk_offset = align(packed_offset + len(packed_data), AUX_ALIGN)
    dtb_offset = align(ramdisk_offset + len(ramdisk), AUX_ALIGN)
    body = bytearray(dtb_offset + len(dtb))
    body[packed_offset:packed_offset + len(packed_data)] = packed_data
    body[ramdisk_offset:ramdisk_offset + len(ramdisk)] = ramdisk
    body[dtb_offset:dtb_offset + len(dtb)] = dtb

    header = body[:AUX_HEADER]
    header[:16] = AUX_MAGIC.ljust(16, b"\0")
    struct.pack_into(
        "<IIQQQQQQQQIIII",
        header,
        16,
        1,
        AUX_HEADER,
        len(kernel),
        len(packed_data),
        ramdisk_offset,
        len(ramdisk),
        dtb_offset,
        len(dtb),
        kernel_offset,
        kernel_span,
        kernel_addr,
        ramdisk_addr,
        tags_addr,
        page,
    )
    header[104:136] = hashlib.sha256(kernel).digest()
    header[136:168] = hashlib.sha256(packed_data).digest()
    header[168:200] = hashlib.sha256(ramdisk).digest()
    header[200:232] = hashlib.sha256(dtb).digest()
    header[232:264] = hashlib.sha256(data).digest()
    cmdline = data[64:576].split(b"\0", 1)[0]
    extra_cmdline = data[608:1632].split(b"\0", 1)[0]
    combined_cmdline = cmdline + (b" " if cmdline and extra_cmdline else b"") + extra_cmdline
    if len(combined_cmdline) >= 1536:
        raise ValueError("AuxiliaryOS command line exceeds payload header")
    header[264:264 + len(combined_cmdline)] = combined_cmdline
    body[:AUX_HEADER] = header
    return bytes(body), {
        "format": "SUNUEFI-AUXv1",
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "source_bytes": len(data),
        "kernel_bytes": len(kernel),
        "kernel_packed_bytes": len(packed_data),
        "kernel_packed_sha256": hashlib.sha256(packed_data).hexdigest(),
        "kernel_offset": kernel_offset,
        "kernel_span": kernel_span,
        "kernel_address": kernel_addr,
        "ramdisk_bytes": len(ramdisk),
        "ramdisk_offset": ramdisk_offset,
        "ramdisk_sha256": hashlib.sha256(ramdisk).hexdigest(),
        "dtb_bytes": len(dtb),
        "dtb_offset": dtb_offset,
        "dtb_sha256": hashlib.sha256(dtb).hexdigest(),
        "payload_bytes": len(body),
        "payload_sha256": hashlib.sha256(body).hexdigest(),
        "compression": "EDK2-LZMA",
        "full_auxiliaryos": True,
    }
