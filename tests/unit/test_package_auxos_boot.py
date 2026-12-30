"""The AuxOsBoot payload keeps one byte layout on both conversion tools."""

import gzip
import hashlib
import io
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from analyze_capture import parse_fdt
from build_auxos_efi import append_payload, set_extra_cmdline
from package_auxos_boot import AUX_HEADER, MAX_DTB, MAX_RAMDISK, PAGE, compact, compact_embedded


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


APK_KERNEL_ZST = bytes.fromhex(
    "28b52ffd60000ffd0000984d5a00400000005045000064aa000b02000a000410005ff7b1a5317b9f43"
)
NON_PE_KERNEL_ZST = bytes.fromhex(
    "28b52ffd60000f9d0000480000100041524d6400031000c0f7b5077758"
)


def apk(kernel, kernel_zst=None, *, compressed_digest=None, kernel_digest=None):
    if kernel_zst is None:
        kernel_zst = APK_KERNEL_ZST
    compressed_digest = compressed_digest or hashlib.sha256(kernel_zst).hexdigest()
    kernel_digest = kernel_digest or hashlib.sha256(kernel).hexdigest()
    manifest = (
        f"builtin/kernel.zst {compressed_digest} -\n"
        f"builtin/kernel {kernel_digest} -\n"
        "builtin/version.txt " + "0" * 64 + " -\n"
    ).encode()
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, "w") as output:
        output.writestr("assets/asset-manifest.txt", manifest, compress_type=zipfile.ZIP_DEFLATED)
        output.writestr("assets/builtin/kernel.zst", kernel_zst, compress_type=zipfile.ZIP_STORED)
    return archive.getvalue()


def apk_kernel():
    kernel = bytearray(4096)
    kernel[:2] = b"MZ"
    struct.pack_into("<I", kernel, 0x3C, 0x40)
    kernel[0x40:0x44] = b"PE\0\0"
    struct.pack_into("<H", kernel, 0x44, 0xAA64)
    struct.pack_into("<H", kernel, 0x58, 0x20B)
    struct.pack_into("<H", kernel, 0x58 + 68, 10)
    return bytes(kernel)


def minimal_fdt():
    strings = b"linux,initrd-start\0linux,initrd-end\0bootargs\0model\0"
    names = {
        "linux,initrd-start": strings.index(b"linux,initrd-start"),
        "linux,initrd-end": strings.index(b"linux,initrd-end"),
        "bootargs": strings.index(b"bootargs"),
        "model": strings.index(b"model"),
    }
    def prop(name, value):
        return struct.pack(">III", 3, len(value), names[name]) + value + bytes((-len(value)) % 4)
    tree = bytearray()
    tree += struct.pack(">I", 1) + b"/\0\0\0"
    tree += prop("model", b"piano\0")
    tree += struct.pack(">I", 1) + b"chosen\0\0"
    tree += prop("linux,initrd-start", struct.pack(">Q", 0x100000))
    tree += prop("linux,initrd-end", struct.pack(">Q", 0x200000))
    tree += prop("bootargs", b"androidboot.slot_suffix=_b\0")
    tree += struct.pack(">I", 2) + struct.pack(">I", 2) + struct.pack(">I", 9)
    struct_offset = 56
    strings_offset = struct_offset + len(tree)
    total = strings_offset + len(strings)
    header = struct.pack(">10I", 0xD00DFEED, total, struct_offset, strings_offset, 40,
                         17, 16, 0, len(strings), len(tree))
    return header + bytes(16) + bytes(tree) + strings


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

    def test_extra_cmdline_is_stored_after_the_image_cmdline(self):
        source, _, _, _ = image()
        payload, _ = self.convert(source)
        extra = (" androidboot.bootdevice=1d84000.ufshc console=ttyMSM0 "
                 "androidboot.boot_devices=soc/1d84000.ufshc")
        updated = set_extra_cmdline(payload, extra)
        self.assertEqual(updated[264:].split(b"\0", 1)[0],
                         b"console=ttyMSM0 panic=0 reboot_timeout=0 "
                         b"androidboot.bootdevice=1d84000.ufshc "
                         b"androidboot.boot_devices=soc/1d84000.ufshc")
        self.assertEqual(updated[1800:].split(b"\0", 1)[0], b"")

    def test_extra_cmdline_spans_both_fields_up_to_combined_limit(self):
        source, _, _, _ = image()
        payload, _ = self.convert(source)
        base = payload[264:1800].split(b"\0", 1)[0]
        def long_extra(total):
            remaining = total - len(base)
            tokens = []
            while remaining > 62:
                tokens.append(f"t{len(tokens):02d}".ljust(60, "x").encode())
                remaining -= 61
            tokens.append((f"z{len(tokens):02d}" + "y" * 60)[:remaining - 1].encode())
            return " " + b" ".join(tokens).decode()

        merged = set_extra_cmdline(payload, long_extra(2046))
        first = merged[264:1800].split(b"\0", 1)[0]
        second = merged[1800:2312].split(b"\0", 1)[0]
        self.assertEqual(len(first), 1535)
        self.assertEqual(merged[1799], 0)
        self.assertEqual(merged[2311], 0)
        self.assertTrue(second)
        combined = first + second
        self.assertEqual(len(combined), 1536 + 512 - 2)
        self.assertTrue(combined.startswith(base + b" "))
        with self.assertRaisesRegex(ValueError, "too long"):
            set_extra_cmdline(payload, long_extra(2047))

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

    def test_boot_embedded_payload_uses_lzma_and_keeps_original_cmdline(self):
        source, kernel, ramdisk, dtb = image()
        packed = b"LZMA-TEST-PAYLOAD" * 16
        def run(command, **kwargs):
            self.assertEqual(command[1:3], ["-e", "-o"])
            Path(command[3]).write_bytes(packed)
            return subprocess.CompletedProcess(command, 0, stderr=b"")
        with tempfile.TemporaryDirectory(prefix="auxos-embedded-") as temporary:
            path = Path(temporary) / "source.img"
            path.write_bytes(source)
            with mock.patch("package_auxos_boot.subprocess.run", side_effect=run):
                payload, record = compact_embedded(path, Path("fake-lzma"))
        version, header, kernel_bytes, packed_bytes, ramdisk_offset, ramdisk_bytes, \
            dtb_offset, dtb_bytes, kernel_offset, kernel_span, _, _, _, page = \
            struct.unpack_from("<IIQQQQQQQQIIII", payload, 16)
        self.assertEqual((version, header, page), (1, AUX_HEADER, PAGE))
        self.assertEqual((kernel_bytes, packed_bytes), (len(kernel), len(packed)))
        self.assertEqual((kernel_offset, kernel_span), (0, len(kernel)))
        self.assertEqual((ramdisk_offset, ramdisk_bytes), (record["ramdisk_offset"], len(ramdisk)))
        self.assertEqual((dtb_offset, dtb_bytes), (record["dtb_offset"], len(dtb)))
        self.assertEqual(payload[136:168], hashlib.sha256(packed).digest())
        self.assertEqual(payload[AUX_HEADER:AUX_HEADER + len(packed)], packed)
        self.assertEqual(payload[264:].split(b"\0", 1)[0], b"console=ttyMSM0")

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

    def test_apk_outputs_the_kernel_pe_directly_as_the_efi_application(self):
        kernel = apk_kernel()
        output, record = self.convert(apk(kernel))
        self.assertEqual(output, kernel)
        pe_offset = struct.unpack_from("<I", output, 0x3C)[0]
        self.assertEqual(output[pe_offset:pe_offset + 4], b"PE\0\0")
        self.assertEqual(struct.unpack_from("<H", output, pe_offset + 4)[0], 0xAA64)
        self.assertEqual(struct.unpack_from("<H", output, pe_offset + 24)[0], 0x20B)
        self.assertEqual(struct.unpack_from("<H", output, pe_offset + 24 + 68)[0], 10)
        self.assertTrue(record["direct_efi"])
        self.assertTrue(record["single_file"])
        self.assertEqual(record["source_kind"], "apk")
        self.assertEqual(record["payload_bytes"], len(kernel))

    def test_apk_rejects_a_kernel_without_a_uefi_pe_header(self):
        kernel = bytearray(4096)
        kernel[56:60] = b"ARMd"
        struct.pack_into("<QQ", kernel, 8, 0, len(kernel))
        with self.assertRaisesRegex(ValueError, "not a UEFI PE image"):
            self.convert(apk(bytes(kernel), NON_PE_KERNEL_ZST))

    def test_apk_rejects_manifest_hash_mismatch(self):
        kernel = apk_kernel()
        with self.assertRaisesRegex(ValueError, "kernel.zst does not match"):
            self.convert(apk(kernel, compressed_digest="0" * 64))
        with self.assertRaisesRegex(ValueError, "Decompressed APK kernel does not match"):
            self.convert(apk(kernel, kernel_digest="0" * 64))

    def test_device_installer_materializes_runtime_fdt_and_cmdline(self):
        script = (ROOT / "android/module/install-auxos.sh").read_bytes().replace(b"\r\n", b"\n")
        self.assertNotIn(b"\r", script)
        syntax = subprocess.run(["sh", "-n"], input=script, capture_output=True)
        self.assertEqual(syntax.returncode, 0, syntax.stderr.decode())
        self.assertIn(b"live_dtb=/sys/firmware/fdt", script)
        self.assertIn(
            b"auxos_cmdline='loglevel=6 panic=30 qcom_scm.download_mode=mini "
            b"usb_gadget_functions=adb display_no_firmware_fb'", script)
        self.assertIn(b'set -- "$@" "$dtb" "$auxos_cmdline"', script)
        self.assertIn(b'set -- "$@" --extra-cmdline "$auxos_extra"', script)
        self.assertNotIn(b"display_no_firmware_fb", script.split(b"auxos_extra=", 1)[1])
        self.assertIn(b'result=$("$tool" "$@")', script)
        self.assertNotIn(b'"$mnt/dtb.dtb"', script)
        self.assertIn(b'piano_auxos_clean_runtime_fdt "$dtb"', script)
        self.assertIn(b'piano_auxos_runtime_cmdline "$auxos_cmdline"', script)
        self.assertIn(b"piano_auxos_runtime_cmdline ''", script)

    def test_runtime_fdt_cleanup_drops_stale_chosen_properties(self):
        with tempfile.TemporaryDirectory(prefix="auxos-fdt-") as temporary:
            root = Path(temporary)
            common = root / "common.sh"
            common.write_bytes((ROOT / "android/module/common.sh").read_bytes().replace(b"\r\n", b"\n"))
            dtb = root / "live.dtb"
            dtb.write_bytes(minimal_fdt())
            result = subprocess.run(
                ["sh", "-c", '. "$1"; piano_auxos_clean_runtime_fdt "$2" "$3"',
                 "fixture", str(common), str(dtb), str(root / "strings.bin")],
                capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            chosen = parse_fdt(dtb.read_bytes())["/chosen"]
            for stale in ("linux,initrd-start", "linux,initrd-end", "bootargs"):
                self.assertNotIn(stale, chosen)
            self.assertIn(b"piano", parse_fdt(dtb.read_bytes())["/"]["model"])

    def test_runtime_cmdline_adds_android_identity_and_panel(self):
        with tempfile.TemporaryDirectory(prefix="auxos-cmdline-") as temporary:
            root = Path(temporary)
            common = root / "common.sh"
            common.write_bytes((ROOT / "android/module/common.sh").read_bytes().replace(b"\r\n", b"\n"))
            proc = root / "cmdline"
            proc.write_text(
                "loglevel=6 panic=10 androidboot.verifiedbootstate=orange "
                "androidboot.vbmeta.digest=abc bootinfo.pureason=0x80081 "
                "hwid.hwid_value=589824 androidboot.bootdevice=1d84000.ufshc "
                "androidboot.fstab_suffix=default "
                "androidboot.boot_devices=soc/1d84000.ufshc "
                "androidboot.serialno=194ed9db androidboot.baseband=apq "
                "msm_drm.dsi_display0=qcom,mdss_dsi_p81_42_02_0a_dualdsi_dsc_vid: "
                "androidboot.selinux=permissive androidboot.slot_suffix=_b "
                "rootwait ro init=/init androidboot.dtbo_idx=0 "
                "boottime.ablt=19310 mtdoops.boot_index=1130 "
                "bootmonitor.blackbox=1001 androidboot.vbmeta.digest=abc\n",
                encoding="utf-8")
            result = subprocess.run(
                ["sh", "-c", '. "$1"; piano_auxos_runtime_cmdline "$2" "$3" "$4" "$5"',
                 "fixture", str(common), "loglevel=6 panic=30 qcom_scm.download_mode=mini",
                 "", "", str(proc)],
                text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            tokens = result.stdout.strip().split()
            self.assertEqual(
                tokens[:3],
                ["loglevel=6", "panic=30", "qcom_scm.download_mode=mini"])
            self.assertNotIn("panic=10", tokens)
            for expected in (
                    "androidboot.verifiedbootstate=orange",
                    "androidboot.keymaster=1",
                    "androidboot.vbmeta.device=PARTUUID=22d93361-266c-8d4c-bc42-3fd635e6a008",
                    "androidboot.vbmeta.digest=abc",
                    "androidboot.hwversion=9.9.0",
                    "androidboot.hwc=CN",
                    "androidboot.hwlevel=MP",
                    "androidboot.panel_build_id=Pff",
                    "androidboot.display_ap_spr=0",
                    "androidboot.ori=01",
                    "androidboot.baseband=apq",
                    "androidboot.fstab_suffix=default",
                    "androidboot.bootdevice=1d84000.ufshc",
                    "androidboot.boot_devices=soc/1d84000.ufshc",
                    "androidboot.serialno=194ed9db",
                    "androidboot.slot_suffix=_b",
                    "androidboot.dtbo_idx=0",
                    "androidboot.dtb_idx=0",
                    "androidboot.force_normal_boot=1",
                    "debug_ext.initrd_size=0",
                    "bootinfo.pureason=0x80081",
                    "bootinfo.pdreason=0x2",
                    "hwid.hwid_value=589824",
                    "boottime.ablt=19310",
                    "mtdoops.boot_index=1130",
                    "msm_drm.dsi_display0=qcom,mdss_dsi_p81_42_02_0a_dualdsi_dsc_vid:",
                    "msm_drm.oled_wp=927c7b",
                    "msm_drm.panel_build_id=Pff",
                    "msm_drm.debugpolicy=0x20",
                    "msm_kgsl.preempt_enable=0",
                    "rootwait", "ro", "init=/init",
                    "log_buf_len=2M", "console=ttynull",
                    "mtdoops.mtddev=0",
                    "mca_log.charge_boot_mode=0",
                    "bootmonitor.blackbox=1001"):
                self.assertIn(expected, tokens)
            proc.write_text(
                "stack_depot_disable=on kvm-arm.mode=protected other=1\n",
                encoding="utf-8")
            fallback = subprocess.run(
                ["sh", "-c", '. "$1"; piano_auxos_runtime_cmdline "$2" "$3" "$4" "$5"',
                 "fixture", str(common), "loglevel=6", "_b", "194ed9db", str(proc)],
                text=True, capture_output=True)
            self.assertEqual(fallback.returncode, 0, fallback.stderr)
            tokens = fallback.stdout.strip().split()
            self.assertEqual(tokens[0], "loglevel=6")
            for excluded in ("other=1", "stack_depot_disable=on",
                             "kvm-arm.mode=protected"):
                self.assertNotIn(excluded, tokens)
            for expected in (
                    "androidboot.slot_suffix=_b",
                    "androidboot.serialno=194ed9db",
                    "androidboot.verifiedbootstate=orange",
                    "androidboot.vbmeta.digest=514c8c6c06a89b3d4cacbc976abbbd39aa45b8123a69127f701d1e60386fedc7"):
                self.assertIn(expected, tokens)


if __name__ == "__main__":
    unittest.main()
