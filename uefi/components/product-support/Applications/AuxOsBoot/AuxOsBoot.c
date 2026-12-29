// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone AuxOS loader. The AuxiliaryOS payload is appended to this PE by
// tools/build_auxos_efi.py; the application never reads another ESP file.
#include <Uefi.h>
#include <Guid/Fdt.h>
#include <Protocol/LoadedImage.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/BaseCryptLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/MemoryMapLib.h>
#include <Library/PianoProductExitLib.h>
#include "PianoPanelSelection.h"
#include "PianoProductBootObjects.h"

#pragma pack(1)
typedef struct {
  UINT8 Magic[16];UINT32 Version,HeaderBytes;
  UINT64 KernelBytes,KernelPackedBytes,RamdiskOffset,RamdiskBytes,DtbOffset,DtbBytes;
  UINT64 KernelOffset,KernelSpan;
  UINT32 KernelAddress,RamdiskAddress,TagsAddress,PageSize;
  UINT8 KernelSha[32],PackedSha[32],RamdiskSha[32],DtbSha[32],SourceSha[32];
  CHAR8 Cmdline[1536],ExtraCmdline[512];
} PIANO_AUX_PAYLOAD;
#pragma pack()

#define RAW_KERNEL 0xA8000000ULL
#define RAW_DTB 0xB0000000ULL
#define RAW_INITRD 0xB0200000ULL
#define RAW_INITRD_MAX 0x1000000U
#define RAW_DTB_MAX 0x200000U
STATIC CONST UINT8 mPayloadMagic[16]={'S','U','N','U','E','F','I','-','A','U','X','v','1',0,0,0};

STATIC BOOLEAN Overlap(UINT64 A,UINT64 N,UINT64 B,UINT64 M){
  return N&&M&&(A>MAX_UINT64-N||B>MAX_UINT64-M||(A<B+M&&B<A+N));
}
// The same fixed Kernel reservation used by the resident product. The map
// lookup keeps the loader from treating arbitrary RAM as the reserved window.
STATIC BOOLEAN Destination(CONST EFI_LOADED_IMAGE_PROTOCOL *L,UINT64 A,UINTN N){
  if(!N||A>MAX_UINT64-N||Overlap(A,N,(UINTN)L->ImageBase,(UINTN)L->ImageSize))return FALSE;
  EFI_MEMORY_REGION_DESCRIPTOR *Map=NULL;UINT8 Count=0;GetMemoryMap(&Map,&Count);
  if(Map==NULL)return FALSE;
  for(UINTN I=0;I<Count;++I)if(!AsciiStrCmp(Map[I].Name,"Kernel")&&Map[I].Address==RAW_KERNEL&&
    Map[I].Length==0x10000000&&Map[I].MemoryType==EfiReservedMemoryType&&
    Map[I].ResourceType==EFI_RESOURCE_SYSTEM_MEMORY&&Map[I].ArmAttributes==WRITE_BACK_XN&&
    A>=Map[I].Address&&A-Map[I].Address<Map[I].Length&&N<=Map[I].Length-(A-Map[I].Address))return TRUE;
  return FALSE;
}
// Android DTBs name the node memory@<base>, not /memory. Accept both forms.
STATIC INT32 FindMemory(CONST VOID *Fdt){
  INT32 Node=FdtPathOffset(Fdt,"/memory");
  if(Node>=0)return Node;
  for(INT32 Child=FdtFirstSubnode(Fdt,0);Child>=0;Child=FdtNextSubnode(Fdt,Child)){
    INT32 Length=0;CONST CHAR8 *Name=FdtGetName(Fdt,Child,&Length);
    if(Name&&(!AsciiStrCmp(Name,"memory")||!AsciiStrnCmp(Name,"memory@",7)))return Child;
  }
  return -1;
}
// AuxOS ships a placeholder memory node. Keep its device/reserved-memory
// topology and replace only the memory reg property with the validated map.
STATIC EFI_STATUS AuxMemory(CONST VOID *Fdt,VOID *Tree,UINT64 Kernel,UINT64 KernelBytes,
  UINTN DtbBytes,UINT64 InitrdBytes){
  CONST VOID *Trees[]={Fdt,Tree};
  for(UINTN I=0;I<ARRAY_SIZE(Trees);++I){
    INT32 Bytes;
    CONST VOID *AddressCells=FdtGetProp(Trees[I],0,"#address-cells",&Bytes);
    if(!AddressCells||Bytes!=4||ReadUnaligned32(AddressCells)!=SwapBytes32(2))return EFI_UNSUPPORTED;
    CONST VOID *SizeCells=FdtGetProp(Trees[I],0,"#size-cells",&Bytes);
    if(!SizeCells||Bytes!=4||ReadUnaligned32(SizeCells)!=SwapBytes32(2))return EFI_UNSUPPORTED;
  }
  INT32 Source=FindMemory(Fdt),Target=FindMemory(Tree),Bytes;
  if(Source<0||Target<0)return EFI_NOT_FOUND;
  CONST UINT8 *Reg=FdtGetProp(Fdt,Source,"reg",&Bytes);
  if(!Reg||Bytes<=0||Bytes%16)return EFI_COMPROMISED_DATA;
  CONST UINT64 Starts[]={Kernel,RAW_DTB,RAW_INITRD};
  CONST UINT64 Sizes[]={KernelBytes,DtbBytes,InitrdBytes};
  UINTN Covered=0,Required=0;
  for(UINTN I=0;I<ARRAY_SIZE(Sizes);++I)if(Sizes[I])Required|=(UINTN)1<<I;
  for(INT32 Offset=0;Offset<Bytes;Offset+=16){
    UINT64 Base=SwapBytes64(ReadUnaligned64((CONST UINT64 *)(Reg+Offset)));
    UINT64 Length=SwapBytes64(ReadUnaligned64((CONST UINT64 *)(Reg+Offset+8)));
    if(Length>MAX_UINT64-Base)return EFI_COMPROMISED_DATA;
    for(UINTN I=0;I<ARRAY_SIZE(Starts);++I){
      if(Sizes[I]&&Starts[I]>=Base&&Starts[I]-Base<Length&&Sizes[I]<=Length-(Starts[I]-Base))Covered|=(UINTN)1<<I;
    }
  }
  if(Covered!=Required)return EFI_NOT_READY;
  if(FdtSetProp(Tree,Target,"reg",Reg,(UINT32)Bytes))return EFI_COMPROMISED_DATA;
  return EFI_SUCCESS;
}
STATIC BOOLEAN ValidHeader(CONST UINT8 *Aux,UINTN Available,PIANO_AUX_PAYLOAD *H){
  if(Available<sizeof(*H))return FALSE;
  CopyMem(H,Aux,sizeof(*H));
  // The header must fit inside the bytes that were actually loaded. Without
  // this check a magic near the image end makes Available-HeaderBytes wrap.
  if(H->HeaderBytes>Available-sizeof(*H))return FALSE;
  BOOLEAN Single=H->RamdiskBytes==0&&H->DtbBytes==0&&H->RamdiskOffset==0&&H->DtbOffset==0;
  BOOLEAN Full=H->RamdiskBytes>0&&H->RamdiskBytes<=RAW_INITRD_MAX&&
    H->DtbBytes>=40&&H->DtbBytes<=RAW_DTB_MAX-0x10000&&H->RamdiskOffset%4096==0&&H->DtbOffset%4096==0&&
    H->RamdiskOffset<=Available&&H->RamdiskBytes<=Available-H->RamdiskOffset&&
    H->DtbOffset<=Available&&H->DtbBytes<=Available-H->DtbOffset;
  if(CompareMem(H->Magic,mPayloadMagic,sizeof(mPayloadMagic))||H->Version!=2||H->HeaderBytes!=0x1000||
     H->KernelBytes<64||H->KernelBytes>0x4000000||H->KernelPackedBytes!=H->KernelBytes||
     H->PageSize!=2048||H->KernelOffset%4096||H->KernelSpan<H->KernelBytes||H->KernelSpan>RAW_DTB-RAW_KERNEL||
     (!Single&&!Full)||H->KernelBytes>Available-H->HeaderBytes||H->Cmdline[1535]||H->ExtraCmdline[511])return FALSE;
  return TRUE;
}
// Scan the loaded PE image from the end. The appended payload is the last
// copy; the smaller magic constant in .data fails the full header checks.
STATIC CONST UINT8 *FindPayload(CONST UINT8 *Base,UINTN Size,PIANO_AUX_PAYLOAD *Header){
  if(Size<sizeof(*Header))return NULL;
  for(UINTN Pos=Size-sizeof(*Header);;--Pos){
    if(!CompareMem(Base+Pos,mPayloadMagic,sizeof(mPayloadMagic))&&
       ValidHeader(Base+Pos,Size-Pos,Header))return Base+Pos;
    if(Pos==0)break;
  }
  return NULL;
}
STATIC BOOLEAN KnownAddress(UINT64 Address,UINT64 Bytes,BOOLEAN Handoff){
  EFI_MEMORY_REGION_DESCRIPTOR *Map=NULL;UINT8 Count=0;GetMemoryMap(&Map,&Count);
  if(Map==NULL||!Bytes||Address>MAX_UINT64-Bytes)return FALSE;
  for(UINTN I=0;I<Count;++I){
    BOOLEAN Name=Handoff?!AsciiStrCmp(Map[I].Name,"BootHandoff"):
      (!AsciiStrCmp(Map[I].Name,"Kernel")||!AsciiStrCmp(Map[I].Name,"DXE_Heap")||
       !AsciiStrCmp(Map[I].Name,"DXE_Heap_Upper"));
    if(Name&&Address>=Map[I].Address&&Address-Map[I].Address<Map[I].Length&&
       Bytes<=Map[I].Length-(Address-Map[I].Address))return TRUE;
  }
  return FALSE;
}
STATIC EFI_STATUS FindSystemFdt(CONST VOID **Fdt){
  if(gST->NumberOfTableEntries>1024||(gST->NumberOfTableEntries&&!gST->ConfigurationTable))return EFI_COMPROMISED_DATA;
  CONST VOID *Tree=NULL;
  for(UINTN I=0;I<gST->NumberOfTableEntries;++I){
    if(!CompareMem(&gST->ConfigurationTable[I].VendorGuid,&gFdtTableGuid,sizeof(EFI_GUID))){
      if(Tree)return EFI_COMPROMISED_DATA;Tree=gST->ConfigurationTable[I].VendorTable;
    }
  }
  if(Tree==NULL||((UINTN)Tree&7)||FdtCheckHeader(Tree)||FdtTotalSize(Tree)<40||FdtTotalSize(Tree)>0x200000){
    // The resident core may not have published the FDT table at this point.
    // Read the validated BootShim handoff record instead.
    if(!KnownAddress(0xA7FFF000ULL,16,TRUE))return EFI_NOT_READY;
    CONST volatile UINT64 *Record=(CONST volatile UINT64 *)(UINTN)0xA7FFF000ULL;
    if(Record[0]!=0x534E554546494448ULL)return EFI_NOT_READY;
    UINT64 Address=Record[1];
    if(!KnownAddress(Address,40,FALSE))return EFI_NOT_READY;
    Tree=(CONST VOID *)(UINTN)Address;
  }
  if(!Tree||((UINTN)Tree&7)||FdtCheckHeader(Tree)||FdtTotalSize(Tree)<40||FdtTotalSize(Tree)>0x200000)
    return EFI_NOT_READY;
  *Fdt=Tree;return EFI_SUCCESS;
}
STATIC BOOLEAN BootAlive(VOID){return gST!=NULL&&gST->BootServices==gBS;}
STATIC VOID __attribute__((naked,noreturn)) RawEnter(UINT64 Tree,UINT64 Entry){
  __asm__ volatile("mov x4, x1\nmsr daifset, #15\nmsr cntv_ctl_el0, xzr\nmrs x9, sctlr_el1\n"
    "mov x10, #5\nbic x9, x9, x10\ndsb sy\nmsr sctlr_el1, x9\nisb\nic iallu\ndsb sy\nisb\n"
    "mov x1, xzr\nmov x2, xzr\nmov x3, xzr\nbr x4\n");
}
EFI_STATUS EFIAPI AuxOsBootEntry(EFI_HANDLE Image,EFI_SYSTEM_TABLE *SystemTable){
  EFI_LOADED_IMAGE_PROTOCOL *Loaded=NULL;
  EFI_STATUS Status=gBS->HandleProtocol(Image,&gEfiLoadedImageProtocolGuid,(VOID **)&Loaded);
  if(Status!=EFI_SUCCESS||Loaded==NULL||Loaded->ImageBase==NULL||Loaded->ImageSize==0)return EFI_INVALID_PARAMETER;
  PIANO_AUX_PAYLOAD H;
  CONST UINT8 *Aux=FindPayload(Loaded->ImageBase,Loaded->ImageSize,&H);
  if(Aux==NULL)return EFI_COMPROMISED_DATA;
  CONST VOID *Fdt=NULL;
  Status=FindSystemFdt(&Fdt);if(Status!=EFI_SUCCESS)return Status;
  BOOLEAN Single=H.RamdiskBytes==0&&H.DtbBytes==0;
  CONST UINT8 *Kernel=Aux+H.HeaderBytes;
  CONST UINT8 *Ramdisk=Single?NULL:Aux+H.RamdiskOffset;
  CONST UINT8 *Dtb=Single?(CONST UINT8 *)Fdt:Aux+H.DtbOffset;
  // The packager records each segment's SHA-256 in the appended header.
  // Compare it before touching the reserved kernel window.
  UINT8 Sha[32];
  if(!Sha256HashAll(Kernel,(UINTN)H.KernelBytes,Sha)||CompareMem(Sha,H.KernelSha,32))return EFI_SECURITY_VIOLATION;
  if(Single){
    if(!Sha256HashAll(Kernel,0,Sha)||CompareMem(Sha,H.RamdiskSha,32)||CompareMem(Sha,H.DtbSha,32))
      return EFI_SECURITY_VIOLATION;
  }else if(!Sha256HashAll(Ramdisk,(UINTN)H.RamdiskBytes,Sha)||CompareMem(Sha,H.RamdiskSha,32)||
     !Sha256HashAll(Dtb,(UINTN)H.DtbBytes,Sha)||CompareMem(Sha,H.DtbSha,32))return EFI_SECURITY_VIOLATION;
  UINT64 Address=RAW_KERNEL+H.KernelOffset;
  UINTN FdtBytes=FdtTotalSize(Fdt);
  if(Single&&(FdtBytes<40||FdtBytes>RAW_DTB_MAX-0x10000))return EFI_COMPROMISED_DATA;
  UINTN Capacity=(Single?FdtBytes:(UINTN)H.DtbBytes)+0x10000;
  if(!Destination(Loaded,Address,H.KernelSpan)||!Destination(Loaded,RAW_DTB,Capacity)||
     (!Single&&!Destination(Loaded,RAW_INITRD,(UINTN)H.RamdiskBytes))||
     Overlap(Address,H.KernelSpan,(UINT64)(UINTN)Fdt,FdtBytes)||
     Overlap(RAW_DTB,Capacity,(UINT64)(UINTN)Fdt,FdtBytes)||
     Overlap(RAW_INITRD,H.RamdiskBytes,(UINT64)(UINTN)Fdt,FdtBytes)||
     Overlap(Address,H.KernelSpan,RAW_DTB,Capacity)||Overlap(Address,H.KernelSpan,RAW_INITRD,H.RamdiskBytes)||
     Overlap(RAW_DTB,Capacity,RAW_INITRD,H.RamdiskBytes))return EFI_ACCESS_DENIED;
  CopyMem((VOID *)(UINTN)Address,Kernel,(UINTN)H.KernelBytes);
  if(H.KernelSpan>H.KernelBytes)ZeroMem((VOID *)(UINTN)(Address+H.KernelBytes),(UINTN)(H.KernelSpan-H.KernelBytes));
  if(!Single)CopyMem((VOID *)(UINTN)RAW_INITRD,Ramdisk,(UINTN)H.RamdiskBytes);
  VOID *Tree=(VOID *)(UINTN)RAW_DTB;
  if(FdtOpenInto(Dtb,Tree,(INT32)Capacity))return EFI_COMPROMISED_DATA;
  if(FdtPathOffset(Tree,"/cpus")<0||FdtPathOffset(Tree,"/reserved-memory")<0||
     FdtPathOffset(Tree,"/__fixups__")>=0)return EFI_COMPROMISED_DATA;
  Status=AuxMemory(Fdt,Tree,Address,H.KernelSpan,Capacity,H.RamdiskBytes);
  if(Status!=EFI_SUCCESS)return Status;
  Status=PianoPanelSelectDtb(Tree,Capacity);if(Status!=EFI_SUCCESS)return Status;
  (VOID)PianoProductBootObjectsReemit(BootAlive);
  Status=PianoProductBootObjectsApplyGunyah(Tree,Capacity);if(Status!=EFI_SUCCESS)return Status;
  INT32 Chosen=FdtPathOffset(Tree,"/chosen");if(Chosen<0)return EFI_COMPROMISED_DATA;
  UINT64 Start=SwapBytes64(RAW_INITRD),End=SwapBytes64(RAW_INITRD+H.RamdiskBytes);
  CHAR8 Cmdline[1537];ZeroMem(Cmdline,sizeof(Cmdline));
  UINTN CmdLen=AsciiStrnLenS(H.Cmdline,sizeof(H.Cmdline));
  UINTN ExtraLen=AsciiStrnLenS(H.ExtraCmdline,sizeof(H.ExtraCmdline));
  if(CmdLen+ExtraLen>=sizeof(Cmdline))return EFI_COMPROMISED_DATA;
  CopyMem(Cmdline,H.Cmdline,CmdLen);CopyMem(Cmdline+CmdLen,H.ExtraCmdline,ExtraLen);
  if(Single){
    INT32 StartResult=FdtDelProp(Tree,Chosen,"linux,initrd-start");
    INT32 EndResult=FdtDelProp(Tree,Chosen,"linux,initrd-end");
    if((StartResult&&StartResult!=-1)||(EndResult&&EndResult!=-1))return EFI_COMPROMISED_DATA;
  }else if(FdtSetProp(Tree,Chosen,"linux,initrd-start",&Start,sizeof(Start))||
     FdtSetProp(Tree,Chosen,"linux,initrd-end",&End,sizeof(End)))return EFI_COMPROMISED_DATA;
  if(FdtSetProp(Tree,Chosen,"bootargs",Cmdline,(INT32)AsciiStrLen(Cmdline)+1))return EFI_COMPROMISED_DATA;
  STATIC CONST CHAR8 *Drop[]={"kaslr-seed","rng-seed","linux,uefi-system-table","linux,uefi-mmap-start",
    "linux,uefi-mmap-size","linux,uefi-mmap-desc-size","linux,uefi-mmap-desc-ver"};
  for(UINTN I=0;I<ARRAY_SIZE(Drop);++I){INT32 D=FdtDelProp(Tree,Chosen,Drop[I]);if(D&&D!=-1)return EFI_COMPROMISED_DATA;}
  if(FdtPack(Tree))return EFI_COMPROMISED_DATA;
  WriteBackInvalidateDataCacheRange((VOID *)(UINTN)Address,(UINTN)H.KernelSpan);
  WriteBackInvalidateDataCacheRange(Tree,Capacity);
  if(!Single)WriteBackInvalidateDataCacheRange((VOID *)(UINTN)RAW_INITRD,(UINTN)H.RamdiskBytes);
  // CoreExitBootServices retires the product owners and validates this image
  // natively before terminating the map. Calling the library here as well
  // would notify the provider twice and its second BeforeExit is refused.
  // The map buffer stays allocated: freeing it would invalidate the key that
  // the same boot-services call just returned. The spare descriptors absorb
  // the pool allocation made just above; EFI_BUFFER_TOO_SMALL here is a real
  // loader failure, not a reason to report the app's identity error.
  UINTN Size=0,DescriptorSize=0,Key=0;UINT32 Version=0;
  Status=gBS->GetMemoryMap(&Size,NULL,&Key,&DescriptorSize,&Version);
  if(Status!=EFI_BUFFER_TOO_SMALL||DescriptorSize==0||DescriptorSize>MAX_UINTN/64||
     Size>MAX_UINTN-64*DescriptorSize)return EFI_COMPROMISED_DATA;
  UINTN MapCapacity=Size+64*DescriptorSize;
  EFI_MEMORY_DESCRIPTOR *Map=AllocatePool(MapCapacity);
  if(Map==NULL)return EFI_OUT_OF_RESOURCES;
  EFI_STATUS Exit=EFI_INVALID_PARAMETER;
  for(UINTN Attempt=0;Attempt<2;++Attempt){
    Size=MapCapacity;
    Status=gBS->GetMemoryMap(&Size,Map,&Key,&DescriptorSize,&Version);
    if(Status!=EFI_SUCCESS)return Status==EFI_BUFFER_TOO_SMALL?EFI_BAD_BUFFER_SIZE:Status;
    Exit=gBS->ExitBootServices(Image,Key);
    if(Exit==EFI_SUCCESS)break;
    // Retiring the owners changes the map; retry with the current key.
    if(Exit!=EFI_INVALID_PARAMETER)break;
  }
  Status=PianoProductExitBootServicesResult(Exit,Exit==EFI_INVALID_PARAMETER);
  if(Status!=EFI_SUCCESS)return Status;
  RawEnter(RAW_DTB,Address);
  return EFI_ABORTED;
}
