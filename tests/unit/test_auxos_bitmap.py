"""Compile the actual EFI bitmap helpers with libfdt and check AXUM independently."""
from pathlib import Path
import os
import struct
import subprocess
import tempfile
import unittest
import zlib

SOURCE = Path(__file__).resolve().parents[2] / "uefi/components/product-support/Applications/AuxOsBoot/AuxOsBoot.c"
PRE = r"""
#include <libfdt.h>
#include <sys/mman.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
typedef uint64_t UINT64, UINTN;
typedef uint32_t UINT32;
typedef uint8_t UINT8;
typedef int32_t INT32;
typedef long INTN;
typedef int BOOLEAN;
typedef char CHAR8;
#define CONST const
#define STATIC static
#define TRUE 1
#define FALSE 0
#define VOID void
#define MAX_UINT64 UINT64_MAX
#define RAW_DTB 0xb0000000ULL
#define EFI_SUCCESS 0
#define ALIGN_VALUE(x,a) (((x)+(a)-1)&~((uint64_t)(a)-1))
#define SwapBytes64 __builtin_bswap64
#define SwapBytes32 __builtin_bswap32
#define AllocateZeroPool(n) calloc(1,n)
#define FreePool free
#define AsciiStrCmp strcmp
#define AsciiStrnCmp strncmp
#define FdtGetProp fdt_getprop
#define FdtGetName fdt_get_name
#define FdtPathOffset fdt_path_offset
#define FdtFirstSubnode fdt_first_subnode
#define FdtNextSubnode fdt_next_subnode
#define FdtGetReserveMapEntry fdt_get_mem_rsv
#define FdtGetNumberOfReserveMapEntries fdt_num_mem_rsv
#define FdtOpenInto fdt_open_into
#define FdtSetProp fdt_setprop
#define FdtPack fdt_pack
static UINT64 ReadUnaligned64(const UINT64 *p){UINT64 x;memcpy(&x,p,8);return x;}
static int crc(void *p,UINTN n,UINT32 *c){*c=crc32(0,p,n);return 0;}
static struct {int (*CalculateCrc32)(void*,UINTN,UINT32*);} bs={crc},*gBS=&bs;
"""
MAIN = r"""
int main(int argc,char **argv){
  const UINTN cap=2097152,addr=0xaa8c9000;
  if(argc==1){
    unsigned char reg[2048];
    size_t len=fread(reg,1,sizeof reg,stdin),n;
    unsigned char *p=AuxBitmap(reg,len,addr,cap,&n);
    if(p){fwrite(p,1,n,stdout);free(p);}
    return 0;
  }
  char *tree=malloc(cap),*tail=mmap((void*)addr,cap,3,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
  assert((uintptr_t)tail==addr);
  FILE *fp=fopen(argv[1],"rb");assert(fp&&fread(tree,1,cap,fp)>40);fclose(fp);
  assert(!fdt_open_into(tree,tree,cap));
  int c=FdtPathOffset(tree,"/chosen"),len;
  assert(!fdt_setprop_string(tree,c,"bootargs"," sun_dtb=1 sun_um=0 sun_smmu=X00-00000000"));
  assert(!fdt_pack(tree));
  assert(!AuxTryBitmap(tree,tail,4096,18));
  assert(AuxTryBitmap(tree,tail,cap,18));
  assert(((char*)FdtGetProp(tail,c,"bootargs",&len))[18]=='1');
  assert(((char*)FdtGetProp(tree,c,"bootargs",&len))[18]=='0');
  const void *data=FdtGetProp(tail,c,"auxiliaryos,unusable-memory",&len);
  assert(data&&len>40);fwrite(data,1,len,stdout);
  assert(!AuxTryBitmap(tail,tree,cap,18));
  return 0;
}
"""


class BitmapTest(unittest.TestCase):
    def test_axum(self):
        src = SOURCE.read_text(encoding="utf-8")
        code = PRE + src[src.index("STATIC BOOLEAN Overlap"):src.index("// The same fixed")]
        code += src[src.index("STATIC INT32 FindMemory"):src.index("// Keep the original DTB")] + MAIN
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "bitmap"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-lfdt", "-lz", "-o", exe],
                           input=code, text=True, check=True)
            def gen(ranges):
                raw = b"".join(struct.pack(">QQ", *r) for r in ranges)
                return subprocess.check_output([exe], input=raw)
            banks = [(0xb0000000, 4096), (0xaa800000, 0x400000), (1, 4096),
                     (0xaa900000, 4096), (0xb0001000, 4096), (0, 0)]
            data = gen(banks)
            self.assertEqual(self.decode(data), [(0, 2), (0xaa800000, 1024), (0xb0000000, 2)])
            self.assertEqual(data, gen(banks[::-1]))
            self.assertFalse(gen(banks[1:]))
            self.assertFalse(gen(banks + [(2**64-1, 10)]))
            self.assertFalse(gen(banks * 15))
            self.assertFalse(gen([(0, 1 << 40)]))
            self.assertEqual(self.decode(gen([(0, 1 << 32)])), [(0, 1 << 20)])
            if os.environ.get("PIANO_DTB"):
                self.decode(subprocess.check_output([exe, os.environ["PIANO_DTB"]]))

    def decode(self, data):
        magic, version, page, count, crc, zero = struct.unpack_from(">6I", data)
        self.assertEqual((magic, version, page, zero), (0x4158554d, 2, 4096, 0))
        self.assertEqual(zlib.crc32(data[:16]+bytes(4)+data[20:]), crc)
        runs = list(struct.iter_unpack(">QQ", data[24:24+16*count]))
        bits = data[24+16*count:]
        expected = 0
        for base, pages in runs:
            if base <= 0xb0000000 < base+pages*page:
                expected += (0xb0000000-base)//page
                break
            expected += pages
        self.assertEqual(len(bits), (sum(n for _, n in runs)+7)//8)
        self.assertEqual(sum(i.bit_count() for i in bits), 1)
        self.assertEqual(bits[expected//8], 1 << (expected%8))
        return runs
