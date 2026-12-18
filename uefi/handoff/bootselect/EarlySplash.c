// SPDX-License-Identifier: BSD-2-Clause-Patent
// Draw only into the inherited Piano framebuffer; no clocks, GPIOs or MMIO.
#include "../../components/product-support/Library/ProductBootManagerLib/ProductSplash.h"
#include "../../components/product-support/Library/ProductBootManagerLib/ProductSplashAssets.h"
#include "EarlyKeys.h"
#include "BootRequest.h"
#include "BootSelect.h"

int PianoEarlySplashAllowed(const void *Fdt);

// The freestanding renderer may lower aggregate initialization/copies to these
// routines. Volatile byte loops prevent recursive compiler substitutions.
void *memset(void *Target,int Value,unsigned long Bytes) {
  volatile unsigned char *P=Target;
  for(unsigned long I=0;I<Bytes;++I)P[I]=(unsigned char)Value;
  return Target;
}
void *memcpy(void *Target,const void *Source,unsigned long Bytes) {
  volatile unsigned char *To=Target;const unsigned char *From=Source;
  for(unsigned long I=0;I<Bytes;++I)To[I]=From[I];
  return Target;
}

#define FRAME_BASE 0xFC800000ULL
#define FRAME_WIDTH 3200U
#define FRAME_HEIGHT 2136U
#define CHOICE_BODY_Y 1010U
#define CHOICE_ROW_X 700U
#define CHOICE_ROW_Y 1150U
#define CHOICE_ROW_W 1800U
#define CHOICE_ROW_H 150U
#define CHOICE_ROW_STEP 180U
#define CHOICE_COUNT_X 690U
#define CHOICE_COUNT_Y 1690U
#define CHOICE_COUNT_W 1900U
#define CHOICE_COUNT_H 130U
#define CHOICE_FOOTER_Y 1880U
#define CHOICE_FOOTER_H 256U

STATIC BOOLEAN EFIAPI Alive(VOID) {return TRUE;}
STATIC volatile BOOLEAN mChoiceRendered;

STATIC VOID FillPixels(volatile UINT32 *D,UINTN Pixels,UINT32 Color) {
  UINT64 Pair=(UINT64)Color|((UINT64)Color<<32);
  if(Pixels && ((UINTN)D&7U)){*D++=Color;--Pixels;}
  while(Pixels>=4){
    volatile UINT64 *Q=(volatile UINT64 *)(UINTN)D;
    Q[0]=Pair;Q[1]=Pair;
    D+=4;Pixels-=4;
  }
  if(Pixels>=2){
    *(volatile UINT64 *)(UINTN)D=Pair;
    D+=2;Pixels-=2;
  }
  if(Pixels)*D=Color;
}

STATIC EFI_STATUS EFIAPI Fill(EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop,EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Pixel,
  EFI_GRAPHICS_OUTPUT_BLT_OPERATION Operation,UINTN SourceX,UINTN SourceY,
  UINTN X,UINTN Y,UINTN Width,UINTN Height,UINTN Delta) {
  (VOID)Gop;
  if(!Pixel || Operation!=EfiBltVideoFill || SourceX || SourceY || Delta ||
     !Width || !Height || X>=FRAME_WIDTH || Y>=FRAME_HEIGHT ||
     Width>FRAME_WIDTH-X || Height>FRAME_HEIGHT-Y)return EFI_INVALID_PARAMETER;
  UINT32 Color=(UINT32)Pixel->Blue|((UINT32)Pixel->Green<<8)|((UINT32)Pixel->Red<<16);
  for(UINTN Row=Y;Row<Y+Height;++Row){
    volatile UINT32 *D=(volatile UINT32 *)(UINTN)(FRAME_BASE+((UINT64)Row*FRAME_WIDTH+X)*4U);
    FillPixels(D,Width,Color);
  }
  return EFI_SUCCESS;
}

STATIC VOID FlushRect(UINT64 X,UINT64 Y,UINT64 Width,UINT64 Height) {
#if defined(__aarch64__)
  UINT64 Sctlr,Ctr;
  __asm__ volatile("mrs %0, sctlr_el1\n mrs %1, ctr_el0":"=r"(Sctlr),"=r"(Ctr));
  if(Sctlr&(1ULL<<2)) {
    UINT64 Line=4ULL<<((Ctr>>16)&15),Stride=(UINT64)FRAME_WIDTH*4U;
    for(UINT64 Row=0;Row<Height;++Row){
      UINT64 First=FRAME_BASE+(Y+Row)*Stride+X*4U;
      UINT64 Start=First&~(Line-1U),Stop=(First+Width*4U+Line-1U)&~(Line-1U);
      for(UINT64 Address=Start;Address<Stop;Address+=Line)
        __asm__ volatile("dc cvac, %0"::"r"(Address):"memory");
    }
  }
  __asm__ volatile("dsb sy":::"memory");
#endif
}
STATIC VOID FlushFrame(VOID) {
  FlushRect(0,0,FRAME_WIDTH,FRAME_HEIGHT);
}
STATIC int CanDraw(CONST VOID *Fdt) {
#if defined(__aarch64__)
  UINT64 El,Sctlr;__asm__ volatile("mrs %0, CurrentEL":"=r"(El));
  if(El!=4)return 0;
  __asm__ volatile("mrs %0, sctlr_el1":"=r"(Sctlr));
  if(Sctlr&1)return 0;
#endif
  return PianoEarlySplashAllowed(Fdt);
}
STATIC VOID DrawBrand(UINT32 Theme,UINT32 HeightLimit) {
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION Info={0};
  Info.HorizontalResolution=FRAME_WIDTH;Info.VerticalResolution=FRAME_HEIGHT;
  Info.PixelFormat=PixelBlueGreenRedReserved8BitPerColor;Info.PixelsPerScanLine=FRAME_WIDTH;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE Mode={0};Mode.Info=&Info;Mode.SizeOfInfo=sizeof(Info);
  EFI_GRAPHICS_OUTPUT_PROTOCOL Gop={0};Gop.Mode=&Mode;Gop.Blt=Fill;
  PIANO_SPLASH_REPORT Report;
  if(PianoProductDrawSplashThemeClip(&Gop,Alive,&Report,Theme==PIANO_BOOT_REQUEST_THEME_DARK,HeightLimit)!=EFI_SUCCESS)return;
}
STATIC VOID Rect(UINT32 X,UINT32 Y,UINT32 W,UINT32 H,UINT32 Rgb) {
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL P={(UINT8)Rgb,(UINT8)(Rgb>>8),(UINT8)(Rgb>>16),0};
  Fill(NULL,&P,EfiBltVideoFill,0,0,X,Y,W,H,0);
}
STATIC VOID Text(CONST CHAR8 *String,UINT32 X,UINT32 Y,UINT32 Scale,UINT32 Rgb) {
  for(UINT32 I=0;String[I];++I) {
    UINT8 Ch=(UINT8)String[I];CONST UINT8 *G=NULL;
    if(Ch>='a'&&Ch<='z')Ch=(UINT8)(Ch-'a'+'A');
    if(Ch>='A'&&Ch<='Z')G=mLetters[Ch-'A'];
    else if(Ch>='0'&&Ch<='9')G=mDigits[Ch-'0'];
    if(!G)continue;
    for(UINT32 Column=0;Column<5;++Column){
      UINT32 Row=0;
      while(Row<7){
        while(Row<7&&!(G[Column]&(1U<<Row)))++Row;
        UINT32 First=Row;
        while(Row<7&&(G[Column]&(1U<<Row)))++Row;
        if(Row>First)Rect(X+(I*6+Column)*Scale,Y+First*Scale,Scale,(Row-First)*Scale,Rgb);
      }
    }
  }
}

VOID PianoEarlyDrawSplash(CONST VOID *Fdt,uint64_t Base,CONST PIANO_BOOT_SELECT_META *M) {
  if(mChoiceRendered)return;
  UINT32 Theme=PIANO_BOOT_REQUEST_THEME_LIGHT;
  if(M){
    UINT64 Pages=(M->OriginalImageSize+4095ULL)&~4095ULL;
    if(Pages<=M->SelectorOffset && PIANO_BOOT_REQUEST_PAGES_BYTES<=M->SelectorOffset-Pages)
      Theme=PianoBootRequestSelectTheme((const void *)(uintptr_t)(Base+Pages),M->AppSha256);
  }
  if(!CanDraw(Fdt))return;
  DrawBrand(Theme,0);
  Text("BOOT MENU",192,1500,9,Theme==PIANO_BOOT_REQUEST_THEME_DARK?0x55DBC7:0x2254B5);
  FlushFrame();
}

STATIC UINT32 ThemeColor(UINT32 Theme,UINT32 Dark,UINT32 Light) {
  return Theme==PIANO_BOOT_REQUEST_THEME_DARK?Dark:Light;
}

STATIC BOOLEAN ChoiceSelected(UINT32 Target,UINT32 Index) {
  return (Index==0 && Target==PIANO_SELECT_NORMAL) ||
         (Index==1 && Target==PIANO_SELECT_RECOVERY) ||
         (Index==2 && Target==PIANO_SELECT_WINDOWS);
}

STATIC VOID DrawChoiceRow(UINT32 Index,UINT32 Target,UINT32 Theme) {
  BOOLEAN Selected=ChoiceSelected(Target,Index);
  UINT32 RowBorderOn=ThemeColor(Theme,0x55DBC7,0x2EBFAC);
  UINT32 RowFillOn=ThemeColor(Theme,0x005047,0xD8F4ED);
  UINT32 RowBorder=ThemeColor(Theme,0x303936,0xD7E1DE);
  UINT32 RowFill=ThemeColor(Theme,0x202724,0xEEF3F1);
  UINT32 Label=ThemeColor(Theme,0xE0E3E1,0x191C1B);
  UINT32 SelectedLabel=ThemeColor(Theme,0x75F8E3,0x006B5F);
  UINT32 X=CHOICE_ROW_X,Y=CHOICE_ROW_Y+Index*CHOICE_ROW_STEP,Border=4;
  UINT32 Edge=Selected?RowBorderOn:RowBorder,Fill=Selected?RowFillOn:RowFill;
  Rect(X,Y,CHOICE_ROW_W,Border,Edge);
  Rect(X,Y+CHOICE_ROW_H-Border,CHOICE_ROW_W,Border,Edge);
  Rect(X,Y+Border,Border,CHOICE_ROW_H-2*Border,Edge);
  Rect(X+CHOICE_ROW_W-Border,Y+Border,Border,CHOICE_ROW_H-2*Border,Edge);
  Rect(X+Border,Y+Border,CHOICE_ROW_W-2*Border,CHOICE_ROW_H-2*Border,Fill);
  if(Index==0)Text("ANDROID",810,Y+45,11,Label);
  else if(Index==1)Text("UEFI",810,Y+45,11,Label);
  else Text("WINDOWS",810,Y+45,11,Label);
  if(Selected)Text("SELECTED",1950,Y+56,8,SelectedLabel);
}

STATIC VOID DrawChoiceRows(UINT32 Target,UINT32 Theme) {
  for(UINT32 I=0;I<3;++I)DrawChoiceRow(I,Target,Theme);
}

STATIC VOID DrawCountdownContents(UINT32 Seconds,UINT32 Theme) {
  if(!Seconds)return;
  UINT32 CountText=ThemeColor(Theme,0xE0E3E1,0x56605E);
  UINT32 Track=ThemeColor(Theme,0x272B2A,0xD7E1DE);
  UINT32 Progress=ThemeColor(Theme,0x55DBC7,0x006B5F);
  CHAR8 Count[]="AUTO START IN 3 SECONDS";Count[14]=(CHAR8)('0'+Seconds);
  Text(Count,700,1710,8,CountText);
  Rect(700,1805,1800,8,Track);
  Rect(700,1805,600*Seconds,8,Progress);
}

STATIC VOID DrawChoiceCountdown(UINT32 Seconds,UINT32 Theme) {
  UINT32 CountBox=ThemeColor(Theme,0x191C1B,0xFFFFFF);
  Rect(CHOICE_COUNT_X,CHOICE_COUNT_Y,CHOICE_COUNT_W,CHOICE_COUNT_H,CountBox);
  DrawCountdownContents(Seconds,Theme);
}

STATIC VOID UpdateChoiceCountdown(UINT32 Seconds,UINT32 Theme) {
  UINT32 CountBox=ThemeColor(Theme,0x191C1B,0xFFFFFF);
  Rect(700,1700,1800,66,CountBox);
  Rect(700,1805,1800,8,CountBox);
  DrawCountdownContents(Seconds,Theme);
}

STATIC VOID DrawChoiceFooter(int HaveKeys,UINT32 Theme) {
  UINT32 FooterBg=ThemeColor(Theme,0x191C1B,0xFFFFFF);
  UINT32 FooterText=ThemeColor(Theme,0xBEC9C5,0x56605E);
  Rect(0,CHOICE_FOOTER_Y,FRAME_WIDTH,CHOICE_FOOTER_H,FooterBg);
  Text(HaveKeys?"VOLUME UP  PREVIOUS     VOLUME DOWN  NEXT":"CONTINUING SAVED STARTUP",192,1910,6,FooterText);
  if(HaveKeys)Text("POWER  CONFIRM     THIS CHOICE IS FOR THIS BOOT ONLY",192,2010,5,FooterText);
}

// Exported for a host-rendered preview of the exact framebuffer drawing code.
VOID PianoEarlyDrawChoiceTheme(unsigned Target,unsigned Seconds,int HaveKeys,int Initial,unsigned Theme) {
  if(Initial) {
    DrawBrand(Theme,CHOICE_BODY_Y);
    Rect(0,CHOICE_BODY_Y,FRAME_WIDTH,FRAME_HEIGHT-CHOICE_BODY_Y,ThemeColor(Theme,0x101413,0xFFFFFF));
    Text("SELECT STARTUP",700,1050,9,ThemeColor(Theme,0xBEC9C5,0x56605E));
  }
  DrawChoiceRows(Target,Theme);
  DrawChoiceCountdown(Seconds,Theme);
  DrawChoiceFooter(HaveKeys,Theme);
  FlushFrame();
}

STATIC VOID UpdateChoiceSelection(UINT32 Previous,UINT32 Selected,int ClearCountdown,UINT32 Theme) {
  for(UINT32 I=0;I<3;++I)if(ChoiceSelected(Previous,I)||ChoiceSelected(Selected,I)){
    DrawChoiceRow(I,Selected,Theme);
    FlushRect(CHOICE_ROW_X,CHOICE_ROW_Y+I*CHOICE_ROW_STEP,CHOICE_ROW_W,CHOICE_ROW_H);
  }
  if(ClearCountdown){
    UpdateChoiceCountdown(0,Theme);
    FlushRect(700,1700,1800,113);
  }
}

VOID PianoEarlyDrawChoice(unsigned Target,unsigned Seconds,int HaveKeys,int Initial) {
  PianoEarlyDrawChoiceTheme(Target,Seconds,HaveKeys,Initial,PIANO_BOOT_REQUEST_THEME_LIGHT);
}

unsigned PianoEarlyChoose(CONST VOID *Fdt,unsigned DefaultTarget,unsigned Theme) {
#if defined(__aarch64__)
  if(!CanDraw(Fdt))return DefaultTarget;
  UINT64 Frequency=PianoEarlyFrequency();
  if(Frequency<1000000 || Frequency>2000000000ULL)return DefaultTarget;
  PIANO_EARLY_KEYS Keys;
  UINT8 Stable=0,Candidate=0,Now=0;
  int HaveKeys=PianoEarlyKeysStart(Fdt,&Keys);
  if(HaveKeys && !PianoEarlyKeysSample(&Keys,&Stable))HaveKeys=0;
  Candidate=Stable;
  // 2/3 are persistent Linux/setup requests. Keep them as the returned target
  // so the firmware still starts them directly; the three-item picker shows
  // UEFI as selected and only a fresh key press overrides the saved request.
  if(DefaultTarget!=PIANO_SELECT_NORMAL && DefaultTarget!=PIANO_SELECT_RECOVERY &&
     DefaultTarget!=PIANO_SELECT_WINDOWS && DefaultTarget!=PIANO_BOOT_REQUEST_LINUX &&
     DefaultTarget!=PIANO_BOOT_REQUEST_SETUP)DefaultTarget=PIANO_SELECT_RECOVERY;
  unsigned Result=DefaultTarget;
  unsigned Selected=DefaultTarget==PIANO_BOOT_REQUEST_LINUX||DefaultTarget==PIANO_BOOT_REQUEST_SETUP?
    PIANO_SELECT_RECOVERY:DefaultTarget;
  unsigned Seconds=3,Samples=0;
  PianoEarlyDrawChoiceTheme(Selected,Seconds,HaveKeys,1,Theme);
  mChoiceRendered=TRUE;
  // Count the full three seconds after the first frame has reached memory.
  UINT64 Start=PianoEarlyCounter(),Deadline=Start+Frequency*3,LastPoll=Start,PowerPressed=0;
  // ABL's power-on key may still be held. Initial held keys never select or
  // confirm. Require fresh debounced edges after the initial snapshot.
  for(;;) {
    UINT64 NowTicks=PianoEarlyCounter();
    if(Deadline) {
      if(NowTicks>=Deadline)break;
      unsigned Remaining=(unsigned)((Deadline-NowTicks+Frequency-1)/Frequency);
      if(Remaining!=Seconds) {
        Seconds=Remaining;
        UpdateChoiceCountdown(Seconds,Theme);
        FlushRect(700,1700,1800,113);
      }
    }
    if(HaveKeys && NowTicks-LastPoll>=Frequency/50) {
      LastPoll=NowTicks;
      if(!PianoEarlyKeysSample(&Keys,&Now)) {
        // Keep polling for confirmation after the user canceled auto-start.
        if(!Deadline) {Samples=0;continue;}
        HaveKeys=0;
        DrawChoiceFooter(0,Theme);
        FlushRect(0,CHOICE_FOOTER_Y,FRAME_WIDTH,CHOICE_FOOTER_H);
        continue;
      }
      if(Now!=Candidate) {Candidate=Now;Samples=1;continue;}
      if(Samples<2)++Samples;
      if(Samples<2 || Stable==Now)continue;
      UINT8 Pressed=Now&~Stable,Released=Stable&~Now;
      // Chords remain reserved for the OEM paths. ABL already owns power-on
      // Recovery/Fastboot detection, and we never emit a direction for a chord.
      if(!(Now&PIANO_EARLY_KEY_POWER) &&
         (Now&(PIANO_EARLY_KEY_UP|PIANO_EARLY_KEY_DOWN))!=
             (PIANO_EARLY_KEY_UP|PIANO_EARLY_KEY_DOWN)) {
        UINT32 Previous=Selected;
        if(Pressed&PIANO_EARLY_KEY_UP) {
          if(Selected==PIANO_SELECT_NORMAL)Selected=PIANO_SELECT_WINDOWS;
          else if(Selected==PIANO_SELECT_WINDOWS)Selected=PIANO_SELECT_RECOVERY;
          else Selected=PIANO_SELECT_NORMAL;
        }
        if(Pressed&PIANO_EARLY_KEY_DOWN) {
          if(Selected==PIANO_SELECT_NORMAL)Selected=PIANO_SELECT_RECOVERY;
          else if(Selected==PIANO_SELECT_RECOVERY)Selected=PIANO_SELECT_WINDOWS;
          else Selected=PIANO_SELECT_NORMAL;
        }
        if(Pressed&(PIANO_EARLY_KEY_UP|PIANO_EARLY_KEY_DOWN)) {
          int ClearCountdown=Deadline!=0;
          Result=Selected;
          Deadline=0;
          UpdateChoiceSelection(Previous,Selected,ClearCountdown,Theme);
        }
      }
      if(Pressed&PIANO_EARLY_KEY_POWER)PowerPressed=NowTicks;
      if((Released&PIANO_EARLY_KEY_POWER) && PowerPressed &&
         NowTicks-PowerPressed<Frequency && !(Now&(PIANO_EARLY_KEY_UP|PIANO_EARLY_KEY_DOWN)))break;
      Stable=Now;
    }
    __asm__ volatile("yield");
  }
  // Leave a visible handoff message. No later native display driver is used
  // on Android; the original GKI sees the exact ABL register/DTB/initrd tuple.
  int Dark=Theme==PIANO_BOOT_REQUEST_THEME_DARK;
  Rect(690,1690,1900,130,Dark?0x191C1B:0xFFFFFF);
  Text(Result==PIANO_SELECT_NORMAL?"STARTING ANDROID":
       Result==PIANO_SELECT_WINDOWS?"STARTING WINDOWS":"STARTING UEFI",
       700,1710,8,Dark?0xBEC9C5:0x56605E);
  FlushRect(CHOICE_COUNT_X,CHOICE_COUNT_Y,CHOICE_COUNT_W,CHOICE_COUNT_H);
  return Result;
#else
  (VOID)Fdt;return DefaultTarget;
#endif
}
