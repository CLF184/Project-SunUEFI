"""The AuxOsBoot payload keeps one byte layout on both conversion tools."""

import gzip
import hashlib
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from build_auxos_efi import append_payload
from package_auxos_boot import AUX_HEADER, MAX_DTB, MAX_RAMDISK, PAGE, compact


def image(ramdisk_size=4090, dtb_size=64, kernel_size=4096):
    kernel = bytearray(kernel_size)
    kernel[56:60] = b"ARMd"
    struct.pack_into("<QQ", kernel, 8, 0, kernel_size)
    dtb = struct.pack(">II", 0xD00DFEED, dtb_size) + bytes(dtb_size - 8)
    packed = gzip.compress(bytes(kernel), compresslevel=9, mtime=0) + dtb
    ramdisk = b"070701" + bytes(ramdisk_size - 6)
    header = bytearray(1632)
    header[:8] = b"ANDROID!"
    struct.pack_into("<I", header, 8, len(packed))
    struct.pack_into("<I", header, 12, 0x8000)
    struct.pack_into("<I", header, 16, len(ramdisk))
    struct.pack_into("<I", header, 20, 0x1000000)
    struct.pack_into("<I", header, 32, 0x100)
    struct.pack_into("<I", header, 36, PAGE)
    struct.pack_into("<I", header, 40, 0)
    header[64:64 + 15] = b"console=ttyMSM0"
    body = bytearray(header)
    body.extend(bytes((-len(body)) % PAGE))
    body.extend(packed)
    body.extend(bytes((-len(body)) % PAGE))
    body.extend(ramdisk)
    return bytes(body), kernel, ramdisk, dtb


def pe_template():
    file_alignment = 0x200
    dos = bytearray(0x40)
    dos[:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x40)
    optional_size = 0xF0
    pe = bytearray(b"PE\0\0")
    pe += struct.pack("<HHIIIHH", 0xAA64, 1, 0, 0, 0, optional_size, 0x0022)
    optional = len(dos) + len(pe)
    pe += bytes(optional_size)
    struct.pack_into("<H", pe, len(pe) - optional_size, 0x20B)
    struct.pack_into("<I", pe, len(pe) - optional_size + 32, 0x1000)
    struct.pack_into("<I", pe, len(pe) - optional_size + 36, file_alignment)
    struct.pack_into("<I", pe, len(pe) - optional_size + 56, 0x1000)
    section = bytearray(40)
    section[:8] = b".reloc\0\0"
    struct.pack_into("<IIII", section, 8, 0x200, 0x1000, 0x200, 0x400)
    struct.pack_into("<I", section, 36, 0x42000040)
    pe += section
    raw = bytearray(file_alignment)
    raw[:4] = b"REL\0"
    base = bytes(dos + pe)
    return base + bytes(0x400 - len(base)) + bytes(raw)


class AuxiliaryOsPackagingTests(unittest.TestCase):
    def convert(self, source):
        with tempfile.TemporaryDirectory(prefix="auxos-pack-") as temporary:
            path = Path(temporary) / "source.img"
            path.write_bytes(source)
            return compact(path)

    def test_payload_header_matches_loader(self):
        source, kernel, ramdisk, dtb = image()
        payload, record = self.convert(source)
        self.assertEqual(payload[:16], b"SUNUEFI-AUXv1".ljust(16, b"\0"))
        version, header, kernel_bytes, packed_bytes, ramdisk_offset, ramdisk_bytes, \
            dtb_offset, dtb_bytes, kernel_offset, kernel_span, _, _, _, page = \
            struct.unpack_from("<IIQQQQQQQQIIII", payload, 16)
        self.assertEqual((version, header, page), (2, AUX_HEADER, PAGE))
        self.assertEqual((kernel_bytes, packed_bytes), (len(kernel), len(kernel)))
        self.assertEqual((ramdisk_offset, ramdisk_bytes), (record["ramdisk_offset"], len(ramdisk)))
        self.assertEqual((dtb_offset, dtb_bytes), (record["dtb_offset"], len(dtb)))
        self.assertEqual((kernel_offset, kernel_span), (0, len(kernel)))
        self.assertEqual(payload[104:136], hashlib.sha256(kernel).digest())
        self.assertEqual(payload[168:200], hashlib.sha256(ramdisk).digest())
        self.assertEqual(payload[200:232], hashlib.sha256(dtb).digest())
        self.assertEqual(payload[264:].split(b"\0", 1)[0], b"console=ttyMSM0 panic=0 reboot_timeout=0")
        self.assertEqual(payload[AUX_HEADER:AUX_HEADER + len(kernel)], kernel)
        self.assertEqual(payload[ramdisk_offset:ramdisk_offset + len(ramdisk)], ramdisk)
        self.assertEqual(payload[dtb_offset:dtb_offset + len(dtb)], dtb)

    def test_payload_replaces_reboot_settings_from_both_cmdline_fields(self):
        source, _, _, _ = image()
        source = bytearray(source)
        cmdline = b"console=ttyMSM0\tpanic=10 panic_reboot_reason=bootloader reboot_timeout=300"
        extra = (b'reboot_timeout_reason=bootloader panic=-1 panic_on_warn=1 '
                 b'label="USB  panic=3 mode" usb_gadget_functions=adb')
        source[64:64 + len(cmdline)] = cmdline
        source[608:608 + len(extra)] = extra
        payload, _ = self.convert(source)
        self.assertEqual(payload[264:].split(b"\0", 1)[0],
                         b'console=ttyMSM0 panic_on_warn=1 label="USB  panic=3 mode" '
                         b'usb_gadget_functions=adb panic=0 reboot_timeout=0')

    def test_append_payload_keeps_section_mapped(self):
        source, _, _, _ = image()
        payload, _ = self.convert(source)
        output, layout = append_payload(pe_template(), payload)
        self.assertEqual(output[layout["payload_offset"]:layout["payload_offset"] + len(payload)], payload)
        self.assertEqual(layout["payload_bytes"], len(payload))
        pe = struct.unpack_from("<I", output, 0x3C)[0]
        optional = pe + 24
        optional_size = struct.unpack_from("<H", output, pe + 20)[0]
        section = optional + optional_size
        characteristics = struct.unpack_from("<I", output, section + 36)[0]
        self.assertTrue(characteristics & 0x40000000)
        self.assertFalse(characteristics & 0x02000000)
        size_of_image = struct.unpack_from("<I", output, optional + 56)[0]
        virtual_size = struct.unpack_from("<I", output, section + 8)[0]
        self.assertGreaterEqual(virtual_size, layout["payload_bytes"])
        self.assertGreater(size_of_image, layout["payload_offset"])

    def test_oversized_ramdisk_is_rejected(self):
        source, _, _, _ = image(ramdisk_size=MAX_RAMDISK + 1)
        with self.assertRaisesRegex(ValueError, "ramdisk exceeds"):
            self.convert(source)

    def test_oversized_dtb_is_rejected(self):
        source, _, _, _ = image(dtb_size=MAX_DTB + 1)
        with self.assertRaisesRegex(ValueError, "DTB exceeds"):
            self.convert(source)


if __name__ == "__main__":
    unittest.main()
