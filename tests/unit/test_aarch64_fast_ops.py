"""Run the exact AArch64 fast kernels under qemu-aarch64 when available."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class AArch64FastOpsTest(unittest.TestCase):
    def test_actual_kernels_match_reference_and_canaries(self):
        clang = next((path for path in (
            ROOT/'build/host-tools/usr/bin/clang',
            Path('/usr/lib/llvm-21/bin/clang'),
        ) if path.is_file()), shutil.which('clang'))
        qemu = shutil.which('qemu-aarch64')
        if not clang or not qemu:
            self.skipTest('AArch64 clang or qemu-aarch64 unavailable')
        with tempfile.TemporaryDirectory(prefix='piano-aarch64-fast-') as out:
            binary = Path(out)/'fast-ops-test'
            build = subprocess.run([
                str(clang), '--target=aarch64-linux-gnu', '-O0', '-ffreestanding',
                '-fno-builtin', '-fno-stack-protector', '-mno-outline-atomics',
                '-nostdlib', '-static', '-fuse-ld=lld', '-Wl,-e,_start',
                '-Wl,--build-id=none', '-I', str(ROOT/'uefi/components/simple-init'),
                str(ROOT/'tests/native/PianoFastOpsAArch64Test.c'), '-o', str(binary),
            ], capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run = subprocess.run([qemu, str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == '__main__':
    unittest.main()
