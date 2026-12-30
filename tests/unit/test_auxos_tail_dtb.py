"""Exercise the loader's actual address calculation without hardware."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
LOADER = ROOT / "uefi/components/product-support/Applications/AuxOsBoot/AuxOsBoot.c"


class TailDtbTests(unittest.TestCase):
    def test_address_and_fallback(self):
        source = LOADER.read_text(encoding="utf-8")
        constants = "\n".join(line for line in source.splitlines()
                              if line.startswith("#define RAW_"))
        body = source[source.index("STATIC UINT64 TailDtb("):source.index("STATIC EFI_STATUS AuxMemory(")]
        program = """
#include <assert.h>
#include <stdint.h>
#define STATIC static
#define ALIGN_VALUE(x,a) (((x)+(a)-1)&~((uint64_t)(a)-1))
typedef uint64_t UINT64, UINTN;
""" + constants + "\n" + body + """
int main(void) {
    UINT64 end=0xb8000000, cap=0x11f6f3;
    assert(TailDtb(RAW_KERNEL,0x28c9000,end,cap)==0xaa8c9000);
    assert(TailDtb(RAW_KERNEL,0x28c8194,end,cap)==0xaa8c9000);
    assert(TailDtb(RAW_KERNEL,0x28c9000,0xaa9e86f3,cap)==0xaa8c9000);
    assert(TailDtb(RAW_KERNEL,0x28c9000,0xaa9e86f2,cap)==RAW_DTB);
    assert(TailDtb(RAW_KERNEL,UINT64_MAX,end,cap)==RAW_DTB);
    assert(TailDtb(RAW_KERNEL-4096,4096,end,cap)==RAW_DTB);
    assert(TailDtb(RAW_DTB-8192,4096,end,cap)==RAW_DTB);
    assert(TailDtb(RAW_KERNEL,4096,RAW_KERNEL,cap)==RAW_DTB);
}
"""
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "check"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=program, text=True, check=True)
            subprocess.run([exe], check=True)
