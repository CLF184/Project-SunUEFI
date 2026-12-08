#!/usr/bin/env python3
"""Convert an AuxiliaryOS Android boot v0 image to SunUEFI boot v2."""

import argparse
import hashlib
import json
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

PAGE = 2048
V0_HEADER = 1632
V2_HEADER = 1660
LOW_BUDGET = 64 * 1024 * 1024
AUX_HEADER = 4096
AUX_ALIGN = 4096
AUX_MAGIC = b"SUNUEFI-AUXv1\0"


def align(value, page=PAGE):
    return (value + page - 1) // page * page


def fdt_bytes(blob):
    if len(blob) < 40:
        raise ValueError("AuxiliaryOS appended DTB is truncated")
    magic, total = struct.unpack_from(">II", blob)
    if magic != 0xD00DFEED or total != len(blob):
        raise ValueError("AuxiliaryOS appended DTB is not one complete tree")


def convert(source):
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

    kernel_gzip = data[page:kernel_end]
    decoder = zlib.decompressobj(wbits=31)
    kernel = decoder.decompress(kernel_gzip) + decoder.flush()
    if not decoder.eof:
        raise ValueError("AuxiliaryOS gzip kernel is incomplete")
    dtb = decoder.unused_data
    if kernel[56:60] != b"ARMd" and kernel[56:60] != b"ARM\x64":
        raise ValueError("AuxiliaryOS kernel is not an AArch64 Image")
    fdt_bytes(dtb)
    ramdisk = data[ramdisk_start:ramdisk_start + ramdisk_size]
    if ramdisk[:6] not in (b"070701", b"070702"):
        raise ValueError("AuxiliaryOS ramdisk is not a raw cpio archive")

    header = bytearray(V2_HEADER)
    header[:8] = b"ANDROID!"
    struct.pack_into("<I", header, 8, len(kernel))
    struct.pack_into("<I", header, 12, kernel_addr)
    struct.pack_into("<I", header, 16, len(ramdisk))
    struct.pack_into("<I", header, 20, ramdisk_addr)
    struct.pack_into("<I", header, 24, 0)
    struct.pack_into("<I", header, 28, second_addr)
    struct.pack_into("<I", header, 32, tags_addr)
    struct.pack_into("<I", header, 36, PAGE)
    struct.pack_into("<I", header, 40, 2)
    struct.pack_into("<I", header, 44, os_version)
    header[48:64] = data[48:64]
    header[64:576] = data[64:576]
    header[608:1632] = data[608:1632]
    struct.pack_into("<I", header, 1632, 0)
    struct.pack_into("<Q", header, 1636, 0)
    struct.pack_into("<I", header, 1644, V2_HEADER)
    struct.pack_into("<I", header, 1648, len(dtb))
    struct.pack_into("<I", header, 1652, tags_addr)

    boot_id = hashlib.sha1()
    for part in (kernel, ramdisk, dtb):
        boot_id.update(part)
        boot_id.update(struct.pack("<I", len(part)))
    header[576:596] = boot_id.digest()

    body = bytearray(header)
    for part in (kernel, ramdisk, dtb):
        body.extend(bytes((-len(body)) % PAGE))
        body.extend(part)
    if len(body) > LOW_BUDGET:
        raise ValueError(f"Converted image is {len(body)} bytes; SunUEFI limit is {LOW_BUDGET}")
    return bytes(body), {
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "source_bytes": len(data),
        "kernel_bytes": len(kernel),
        "ramdisk_bytes": len(ramdisk),
        "dtb_bytes": len(dtb),
        "output_bytes": len(body),
        "output_sha256": hashlib.sha256(body).hexdigest(),
        "header_version": 2,
        "path": "/EFI/AuxiliaryOS/boot.img",
    }


def compact(source, compressor, compressed=True):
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
    kernel_gzip = data[page:kernel_end]
    decoder = zlib.decompressobj(wbits=31)
    kernel = decoder.decompress(kernel_gzip) + decoder.flush()
    dtb = decoder.unused_data
    if not decoder.eof:
        raise ValueError("AuxiliaryOS gzip kernel is incomplete")
    if kernel[56:60] != b"ARMd" and kernel[56:60] != b"ARM\x64":
        raise ValueError("AuxiliaryOS kernel is not an AArch64 Image")
    fdt_bytes(dtb)
    kernel_offset, kernel_span = struct.unpack_from("<QQ", kernel, 8)
    if kernel_offset % 4096 or kernel_span < len(kernel) or kernel_span > 0x10000000:
        raise ValueError("Unsupported AuxiliaryOS kernel placement or span")
    ramdisk = data[ramdisk_start:ramdisk_start + ramdisk_size]
    if ramdisk[:6] not in (b"070701", b"070702"):
        raise ValueError("AuxiliaryOS ramdisk is not a raw cpio archive")

    if compressed:
        if compressor is None or not Path(compressor).is_file():
            raise ValueError("LZMA compressor is required")
        with tempfile.TemporaryDirectory(prefix="auxos-lzma-") as temp:
            temp = Path(temp)
            raw = temp / "kernel.raw"
            packed = temp / "kernel.lzma"
            raw.write_bytes(kernel)
            subprocess.run(
                [str(compressor), "-e", "-o", str(packed), str(raw)],
                check=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
            )
            packed_data = packed.read_bytes()
        if len(packed_data) < 13 or len(packed_data) >= len(kernel):
            raise ValueError("Unexpected LZMA output size")
    else:
        # The ESP has enough room for the raw Image. Keeping it uncompressed
        # lets the loader copy it directly and lets the Android converter avoid
        # carrying an LZMA encoder.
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
        1 if compressed else 2,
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
        "format": "SUNUEFI-AUXv1" if compressed else "SUNUEFI-AUXv2",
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
        "compression": "EDK2-LZMA" if compressed else "none",
        "full_auxiliaryos": True,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="AuxiliaryOS Android boot v0 image")
    parser.add_argument("output", type=Path, help="SunUEFI-compatible Android boot v2 image")
    parser.add_argument("--compact", action="store_true", help="Create the embedded LZMA AuxOS payload instead of boot v2")
    parser.add_argument("--lzma-compressor", type=Path, help="EDK2 LzmaCompress executable")
    args = parser.parse_args()
    if args.output.exists():
        parser.error("Output already exists")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if args.compact:
        if args.lzma_compressor is None:
            parser.error("--compact requires --lzma-compressor")
        image, record = compact(args.source, args.lzma_compressor.resolve())
    else:
        image, record = convert(args.source)
    with args.output.open("xb") as stream:
        stream.write(image)
    print(json.dumps(record, indent=2))


if __name__ == "__main__":
    main()
