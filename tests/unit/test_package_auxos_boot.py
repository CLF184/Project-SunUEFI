"""AuxiliaryOS boot v0 remains byte-equivalent after SunUEFI v2 packaging."""

import gzip
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from package_auxos_boot import PAGE, V0_HEADER, V2_HEADER, convert


def image():
    kernel = bytearray(4096)
    kernel[56:60] = b"ARMd"
    dtb = struct.pack(">II", 0xD00DFEED, 64) + bytes(56)
    compressed = gzip.compress(bytes(kernel), compresslevel=9, mtime=0) + dtb
    ramdisk = b"070701" + bytes(4090 - 6)
    header = bytearray(V0_HEADER)
    header[:8] = b"ANDROID!"
    struct.pack_into("<I", header, 8, len(compressed))
    struct.pack_into("<I", header, 12, 0x8000)
    struct.pack_into("<I", header, 16, len(ramdisk))
    struct.pack_into("<I", header, 20, 0x1000000)
    struct.pack_into("<I", header, 32, 0x100)
    struct.pack_into("<I", header, 36, PAGE)
    struct.pack_into("<I", header, 40, 0)
    header[64:64 + 15] = b"console=ttyMSM0"
    body = bytearray(header)
    body.extend(bytes((-len(body)) % PAGE))
    for part in (compressed, ramdisk):
        body.extend(part)
        body.extend(bytes((-len(body)) % PAGE))
    return bytes(body), kernel, ramdisk, dtb


class AuxiliaryOsPackagingTests(unittest.TestCase):
    def test_v0_is_unpacked_to_bounded_v2(self):
        source, kernel, ramdisk, dtb = image()
        with tempfile.TemporaryDirectory(prefix="auxos-pack-") as temporary:
            path = Path(temporary) / "source.img"
            path.write_bytes(source)
            output, record = convert(path)
            packed = Path(temporary) / "boot.img"
            packed.write_bytes(output)
            packaged = packed.read_bytes()
        self.assertEqual(struct.unpack_from("<I", output, 40)[0], 2)
        self.assertEqual(struct.unpack_from("<I", output, 8)[0], len(kernel))
        self.assertEqual(struct.unpack_from("<I", output, 16)[0], len(ramdisk))
        self.assertEqual(struct.unpack_from("<I", output, 1648)[0], len(dtb))
        cursor = 0
        for size in (V2_HEADER, len(kernel), len(ramdisk), 0, 0):
            cursor = (cursor + PAGE - 1) // PAGE * PAGE + size
        self.assertEqual(output[cursor:cursor + 4], b"\xd0\x0d\xfe\xed")
        self.assertEqual(cursor + len(dtb), len(output))
        self.assertLessEqual(len(output), 64 * 1024 * 1024)
        self.assertEqual(record["output_sha256"], __import__("hashlib").sha256(output).hexdigest())
        self.assertEqual(struct.unpack_from("<I", packaged, 8)[0], len(kernel))
        self.assertEqual(struct.unpack_from("<I", packaged, 16)[0], len(ramdisk))
        self.assertEqual(struct.unpack_from("<I", packaged, 1648)[0], len(dtb))

if __name__ == "__main__":
    unittest.main()
