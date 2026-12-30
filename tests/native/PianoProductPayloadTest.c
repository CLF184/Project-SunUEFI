// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
// The host test only needs the one-shot SHA-256 symbol. Keeping the
// declaration local avoids requiring OpenSSL development headers on builders
// that only ship the runtime library.
extern unsigned char *SHA256(const unsigned char *Data, size_t Bytes, unsigned char *Digest);
#undef NULL
#define PIANO_PRODUCT_PAYLOAD_HOST_TEST 1
#define MDEPKG_NDEBUG 1
#include "../../uefi/core/product/PianoProductPayload.c"
#include "../../uefi/core/usb/PianoFastbootBoot.c"
static UINT64 handoff[64];UINTN PianoProductHostHandoffAddress;
static UINT8 bank[32768];static UINT8 start_be[8],end_be[8],AuxFixture[4096];
static EFI_MEMORY_REGION_DESCRIPTOR regions[4];static UINT8 region_count;
static BOOLEAN bad_fdt,hash_failure;
UINTN EFIAPI AsciiStrLen(CONST CHAR8 *S){return strlen(S);}
INTN EFIAPI AsciiStrCmp(CONST CHAR8 *A,CONST CHAR8 *B){return strcmp(A,B);}
VOID *EFIAPI CopyMem(VOID *A,CONST VOID *B,UINTN N){return memcpy(A,B,N);}
VOID *EFIAPI ZeroMem(VOID *A,UINTN N){return memset(A,0,N);}
INTN EFIAPI CompareMem(CONST VOID *A,CONST VOID *B,UINTN N){return memcmp(A,B,N);}
BOOLEAN EFIAPI Sha256HashAll(CONST VOID *P,UINTN N,UINT8 *D){return !hash_failure && SHA256(P,N,D)!=NULL;}
VOID GetMemoryMap(EFI_MEMORY_REGION_DESCRIPTOR **Map,UINT8 *Count){*Map=regions;*Count=region_count;}
INT32 EFIAPI FdtCheckHeader(CONST VOID *F){assert(F==bank);return bad_fdt?-1:0;}
UINT32 EFIAPI SwapBytes32(UINT32 V){return __builtin_bswap32(V);}
UINT32 EFIAPI Fdt32ToCpu(UINT32 V){return __builtin_bswap32(V);}
INT32 EFIAPI FdtPathOffset(CONST VOID *F,CONST CHAR8 *P){assert(F==bank && !strcmp(P,"/chosen"));return 1;}
CONST VOID *EFIAPI FdtGetProp(CONST VOID *F,INT32 N,CONST CHAR8 *P,INT32 *L){assert(F==bank && N==1);*L=8;return !strcmp(P,"linux,initrd-start")?start_be:end_be;}
static void be(UINT8 *P,UINT64 V){for(unsigned I=0;I<8;I++)P[I]=(UINT8)(V>>(56-8*I));}
#define DIRECT_BASE 4096U
#define SECOND_BASE 8192U
#define IMAGE_DIRECT (DIRECT_BASE+sizeof(APP_HEADER_V2))
#define IMAGE_SECOND (SECOND_BASE+sizeof(APP_HEADER_V2))
#define APP_TOTAL ((UINT64)sizeof(APP_HEADER_V2)+PIANO_PRODUCT_SIMPLEINIT_BYTES+PIANO_PRODUCT_AUX_OS_BYTES)
static void init(const char *file){
  memset(handoff,0,sizeof(handoff));
  FILE *f=fopen(file,"rb");assert(f);memset(bank,0,sizeof(bank));
  assert(fread(bank+IMAGE_DIRECT,1,4096,f)==4096);assert(fgetc(f)==EOF);fclose(f);
  memset(AuxFixture,0,sizeof(AuxFixture));memcpy(AuxFixture,"SUNUEFI-AUXv1",13);
  bank[7]=64; // Actual FdtTotalSize macro reads the big-endian header word.
  APP_HEADER_V2 *h=(APP_HEADER_V2 *)(bank+DIRECT_BASE);
  memcpy(h->Magic,mMagicV2,16);h->Version=2;h->HeaderBytes=sizeof(*h);h->AppBytes=4096;
  memcpy(h->AppHash,mPianoProductSimpleInitSha256,32);h->AuxOffset=sizeof(*h)+4096;
  h->AuxBytes=sizeof(AuxFixture);memcpy(h->AuxHash,mPianoProductAuxOsSha256,32);
  h->AuxFormat=1;h->AuxFlags=0;
  memcpy(bank+DIRECT_BASE+h->AuxOffset,AuxFixture,sizeof(AuxFixture));
  memset(regions,0,sizeof(regions));region_count=2;strcpy(regions[0].Name,"BootHandoff");regions[0].Address=(UINTN)handoff;regions[0].Length=sizeof(handoff);
  strcpy(regions[1].Name,"Kernel");regions[1].Address=(UINTN)bank;regions[1].Length=sizeof(bank);
  handoff[0]=0x534E554546494448ULL;handoff[1]=(UINTN)bank;PianoProductHostHandoffAddress=(UINTN)handoff;
  be(start_be,(UINTN)(bank+DIRECT_BASE));be(end_be,(UINTN)(bank+DIRECT_BASE+APP_TOTAL));bad_fdt=hash_failure=FALSE;
}
int main(int argc,char **argv){
  assert(argc==2);init(argv[1]);PIANO_PRODUCT_PAYLOAD_VIEW v={0},other={0};
  CONST VOID *fdt=NULL;
  assert(PianoProductAcquireSimpleInit(&v,&fdt)==EFI_SUCCESS && v.Image==bank+IMAGE_DIRECT && v.Bytes==4096 && v.Lease && fdt==bank);
  assert(PianoProductValidateSimpleInit(&v)==EFI_SUCCESS);
  CONST VOID *aux=NULL;UINTN aux_bytes=0;CONST UINT8 *aux_sha=NULL;
  assert(PianoProductPayloadGetAuxOs(&v,&aux,&aux_bytes,&aux_sha)==EFI_NOT_FOUND);
  assert(PianoProductAcquireSimpleInit(&other,NULL)==EFI_ALREADY_STARTED && !other.Image && !other.Lease);
  other=v;other.Lease=(VOID *)99;assert(PianoProductValidateSimpleInit(&other)==EFI_ACCESS_DENIED);
  bank[IMAGE_DIRECT+700]^=1;assert(PianoProductValidateSimpleInit(&v)==EFI_SECURITY_VIOLATION);bank[IMAGE_DIRECT+700]^=1;
  assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS && !memcmp(bank+IMAGE_DIRECT,"MZ",2));
  assert(PianoProductValidateSimpleInit(&v)==EFI_ACCESS_DENIED && PianoProductReleaseSimpleInit(&v)==EFI_ACCESS_DENIED);
  init(argv[1]);assert(PianoProductAcquireSimpleInit(&other,NULL)==EFI_SUCCESS && other.Lease!=v.Lease);
  assert(PianoProductValidateSimpleInit(&v)==EFI_ACCESS_DENIED);assert(PianoProductReleaseSimpleInit(&other)==EFI_SUCCESS);
  init(argv[1]);handoff[0]=0;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_NOT_FOUND);
  init(argv[1]);handoff[1]=1;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_NOT_FOUND);
  init(argv[1]);strcpy(regions[0].Name,"Other");assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_ACCESS_DENIED);
  init(argv[1]);bad_fdt=TRUE;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_COMPROMISED_DATA);
  init(argv[1]);be(end_be,(UINTN)(bank+DIRECT_BASE));assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_BAD_BUFFER_SIZE);
  init(argv[1]);be(start_be,1);assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_BAD_BUFFER_SIZE);
  init(argv[1]);((APP_HEADER_V2 *)(bank+DIRECT_BASE))->HeaderBytes=129;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);((APP_HEADER_V2 *)(bank+DIRECT_BASE))->AppBytes=8192;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);((APP_HEADER_V2 *)(bank+DIRECT_BASE))->AppHash[0]^=1;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);((APP_HEADER_V2 *)(bank+DIRECT_BASE))->AuxFormat=2;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);((APP_HEADER_V2 *)(bank+DIRECT_BASE))->AuxOffset=sizeof(APP_HEADER_V2);assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);((APP_HEADER_V2 *)(bank+DIRECT_BASE))->AuxHash[0]^=1;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);bank[DIRECT_BASE+sizeof(APP_HEADER_V2)+4096+700]^=1;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);hash_failure=TRUE;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  // Real ABL v3/v4 semantics: vendor prefix before generic APP, bootconfig tail.
  init(argv[1]);memmove(bank+SECOND_BASE,bank+DIRECT_BASE,(UINTN)APP_TOTAL);memset(bank+DIRECT_BASE,0xa5,4096);
  UINT64 Tail=SECOND_BASE+APP_TOTAL+256;memcpy(bank+Tail,"bootconfig-data\n#BOOTCONFIG\n",27);be(end_be,(UINTN)(bank+Tail+27));
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SUCCESS && v.Image==bank+IMAGE_SECOND);
  assert(PianoProductValidateSimpleInit(&v)==EFI_SUCCESS);assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS);
  // Bogus matching text in vendor bytes cannot bypass version/digest/PE pins.
  init(argv[1]);memmove(bank+SECOND_BASE,bank+DIRECT_BASE,(UINTN)APP_TOTAL);memset(bank+DIRECT_BASE,0,4096);
  memcpy(bank+DIRECT_BASE,mMagicV2,16);be(end_be,(UINTN)(bank+SECOND_BASE+APP_TOTAL));
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SUCCESS && v.Image==bank+IMAGE_SECOND);
  assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS);
  // Two completely valid copies are ambiguous and rejected.
  init(argv[1]);memcpy(bank+DIRECT_BASE+APP_TOTAL,bank+DIRECT_BASE,(UINTN)APP_TOTAL);be(end_be,(UINTN)(bank+DIRECT_BASE+APP_TOTAL*2));
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  // A valid APP elsewhere in mapped RAM, outside declared initrd, is ignored.
  init(argv[1]);be(start_be,(UINTN)(bank+SECOND_BASE));be(end_be,(UINTN)(bank+SECOND_BASE+APP_TOTAL));
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  init(argv[1]);strcpy(regions[1].Name,"DXE_Heap_Upper");
  assert(PianoProductAcquireSimpleInit(&v,&fdt)==EFI_SUCCESS && fdt==bank);assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS);
  init(argv[1]);strcpy(regions[1].Name,"DXE_Heap");regions[1].Length=8192;region_count=4;
  strcpy(regions[2].Name,"Piano_HWFence_Reserved");regions[2].Address=(UINTN)(bank+8192);regions[2].Length=4096;
  strcpy(regions[3].Name,"DXE_Heap_Upper");regions[3].Address=(UINTN)(bank+12288);regions[3].Length=4096;
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_BAD_BUFFER_SIZE); // APP span crosses protected hole
  init(argv[1]);strcpy(regions[1].Name,"DXE_Heap_Upper");regions[1].Length=32;
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_NOT_FOUND); // DT header cannot cross row boundary
  // Combined boot keeps the stock/recovery initrd intact. Only the pinned APP
  // in the selector's bounded container record is accepted as the UI payload.
  init(argv[1]);memmove(bank+SECOND_BASE,bank+DIRECT_BASE,(UINTN)APP_TOTAL);memset(bank+DIRECT_BASE,0xa5,4096);
  EMBEDDED_HEADER *embedded=(EMBEDDED_HEADER *)((UINT8 *)handoff+0x100);
  memcpy(embedded->Magic,"SUNUEFI-EMBEDv1",16);embedded->Version=1;embedded->HeaderBytes=64;
  embedded->AppStart=(UINTN)(bank+SECOND_BASE);embedded->AppSpan=APP_TOTAL;
  embedded->ImageBase=(UINTN)bank;embedded->ImageBytes=sizeof(bank);
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SUCCESS && v.Image==bank+IMAGE_SECOND);
  assert(PianoProductValidateSimpleInit(&v)==EFI_SUCCESS);
  UINT64 original_span=embedded->AppSpan;embedded->AppSpan=MAX_UINT64;
  assert(PianoProductValidateSimpleInit(&v)==EFI_SECURITY_VIOLATION);embedded->AppSpan=original_span;
  embedded->BootTarget=1;assert(PianoProductValidateSimpleInit(&v)==EFI_SECURITY_VIOLATION);embedded->BootTarget=0;
  UINT64 original_base=embedded->ImageBase;embedded->ImageBase=(UINTN)(bank+12288);
  assert(PianoProductValidateSimpleInit(&v)==EFI_SECURITY_VIOLATION);embedded->ImageBase=original_base;
  bank[IMAGE_SECOND+700]^=1;assert(PianoProductValidateSimpleInit(&v)==EFI_SECURITY_VIOLATION);bank[IMAGE_SECOND+700]^=1;
  assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS);
  for(UINT32 Target=1;Target<=4;++Target){
    embedded->Version=2;embedded->HeaderBytes=64;embedded->BootTarget=Target;embedded->Theme=1;
    assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SUCCESS &&
      PianoProductPayloadBootTarget()==Target && PianoProductPayloadBootTheme()==PIANO_PRODUCT_BOOT_THEME_LIGHT);
    assert(PianoProductValidateSimpleInit(&v)==EFI_SUCCESS);
    if(Target==4)
      assert(PianoProductPayloadGetAuxOs(&v,&aux,&aux_bytes,&aux_sha)==EFI_SUCCESS &&
        aux==bank+SECOND_BASE+sizeof(APP_HEADER_V2)+4096 && aux_bytes==sizeof(AuxFixture) &&
        !CompareMem(aux_sha,mPianoProductAuxOsSha256,32));
    else
      assert(PianoProductPayloadGetAuxOs(&v,&aux,&aux_bytes,&aux_sha)==EFI_NOT_FOUND);
    embedded->BootTarget=Target==1?2:1;
    assert(PianoProductValidateSimpleInit(&v)==EFI_MEDIA_CHANGED);
    embedded->BootTarget=Target;
    assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS && PianoProductPayloadBootTarget()==Target &&
      PianoProductPayloadBootTheme()==PIANO_PRODUCT_BOOT_THEME_LIGHT);
  }
  embedded->Version=3;embedded->HeaderBytes=72;embedded->BootTarget=4;embedded->Theme=1;embedded->Flags=0;
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SUCCESS && PianoProductPayloadBootTarget()==4 &&
    PianoProductPayloadBootTheme()==PIANO_PRODUCT_BOOT_THEME_DARK && !PianoProductPayloadBootAuxInstalled());
  assert(PianoProductPayloadGetAuxOs(&v,&aux,&aux_bytes,&aux_sha)==EFI_SUCCESS &&
    aux_bytes==sizeof(AuxFixture) && !CompareMem(aux_sha,mPianoProductAuxOsSha256,32));
  embedded->Theme=0;assert(PianoProductValidateSimpleInit(&v)==EFI_MEDIA_CHANGED);
  embedded->Theme=1;assert(PianoProductValidateSimpleInit(&v)==EFI_SUCCESS);
  embedded->Theme=2;assert(PianoProductValidateSimpleInit(&v)==EFI_SECURITY_VIOLATION);
  embedded->Theme=1;assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS &&
    PianoProductPayloadBootTheme()==PIANO_PRODUCT_BOOT_THEME_DARK);
  embedded->HeaderBytes=64;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  embedded->Version=4;embedded->HeaderBytes=80;embedded->BootTarget=4;embedded->Theme=1;embedded->Flags=1;
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SUCCESS && PianoProductPayloadBootAuxInstalled());
  assert(PianoProductPayloadGetAuxOs(&v,&aux,&aux_bytes,&aux_sha)==EFI_SUCCESS);
  embedded->Flags=0;assert(PianoProductValidateSimpleInit(&v)==EFI_MEDIA_CHANGED);
  embedded->Flags=1;assert(PianoProductValidateSimpleInit(&v)==EFI_SUCCESS);
  embedded->Flags=2;assert(PianoProductValidateSimpleInit(&v)==EFI_SECURITY_VIOLATION);
  embedded->Flags=1;assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS && PianoProductPayloadBootAuxInstalled());
  embedded->HeaderBytes=72;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  embedded->HeaderBytes=80;embedded->Flags=2;
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  embedded->Flags=1;
  embedded->BootTarget=0;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  embedded->BootTarget=5;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SECURITY_VIOLATION);
  // APPv1 remains readable for previously packaged containers.
  init(argv[1]);memmove(bank+DIRECT_BASE+sizeof(APP_HEADER_V1),bank+IMAGE_DIRECT,4096);
  APP_HEADER_V1 *legacy=(APP_HEADER_V1 *)(bank+DIRECT_BASE);memset(legacy,0,sizeof(*legacy));
  memcpy(legacy->Magic,mMagic,16);legacy->Version=1;legacy->HeaderBytes=sizeof(*legacy);legacy->AppBytes=4096;
  memcpy(legacy->AppHash,mPianoProductSimpleInitSha256,32);
  be(end_be,(UINTN)(bank+DIRECT_BASE+sizeof(*legacy)+4096));
  assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_SUCCESS && v.Image==bank+DIRECT_BASE+sizeof(*legacy));
  assert(PianoProductValidateSimpleInit(&v)==EFI_SUCCESS && PianoProductPayloadBootTarget()==0);
  assert(PianoProductPayloadGetAuxOs(&v,&aux,&aux_bytes,&aux_sha)==EFI_NOT_FOUND);
  assert(PianoProductReleaseSimpleInit(&v)==EFI_SUCCESS);
  init(argv[1]);mGeneration=MAX_UINTN;assert(PianoProductAcquireSimpleInit(&v,NULL)==EFI_OUT_OF_RESOURCES);
  puts("Product payload actual C: bounded handoff/FDT/APPv1/digests/PE/theme compatibility, stale loans and no-free release passed; no hardware.");return 0;
}
