#!/usr/bin/env python3
"""Convert an AuxiliaryOS Android boot v0 image to the SUNUEFI-AUXv2 payload."""

import hashlib
import re
import struct
import zlib
from pathlib import Path

PAGE = 2048
V0_HEADER = 1632
LOW_BUDGET = 64 * 1024 * 1024
MAX_KERNEL = 64 * 1024 * 1024
MAX_RAMDISK = 16 * 1024 * 1024
MAX_DTB = 0x1F0000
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


def compact(source):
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
    kernel = decoder.decompress(kernel_gzip, MAX_KERNEL + 1)
    if len(kernel) > MAX_KERNEL or not decoder.eof:
        raise ValueError("AuxiliaryOS gzip kernel is incomplete or exceeds the kernel limit")
    dtb = decoder.unused_data
    if kernel[56:60] != b"ARMd" and kernel[56:60] != b"ARM\x64":
        raise ValueError("AuxiliaryOS kernel is not an AArch64 Image")
    if len(dtb) > MAX_DTB:
        raise ValueError("AuxiliaryOS appended DTB exceeds the loader limit")
    fdt_bytes(dtb)
    kernel_offset, kernel_span = struct.unpack_from("<QQ", kernel, 8)
    if kernel_offset % 4096 or kernel_span < len(kernel) or kernel_span > 0x10000000:
        raise ValueError("Unsupported AuxiliaryOS kernel placement or span")
    if ramdisk_size > MAX_RAMDISK:
        raise ValueError("AuxiliaryOS ramdisk exceeds the loader limit")
    ramdisk = data[ramdisk_start:ramdisk_start + ramdisk_size]
    if ramdisk[:6] not in (b"070701", b"070702"):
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
    if len(combined_cmdline) >= 1536:
        raise ValueError("AuxiliaryOS command line exceeds payload header")
    header[264:264 + len(combined_cmdline)] = combined_cmdline
    body[:AUX_HEADER] = header
    return bytes(body), {
        "format": "SUNUEFI-AUXv2",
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
