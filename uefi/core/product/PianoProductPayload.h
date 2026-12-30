// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <Uefi.h>
#define PIANO_PRODUCT_BOOT_THEME_LIGHT 0U
#define PIANO_PRODUCT_BOOT_THEME_DARK 1U
typedef struct {
  CONST VOID *Image;
  UINTN Bytes;
  UINT8 Sha256[32];
  VOID *Lease;
} PIANO_PRODUCT_PAYLOAD_VIEW;
// The product builder supplies the compiled trusted digest. All addresses
// come from the actual BootShim handoff and bounded /chosen initrd range.
// On success, Fdt receives the device tree from that same validation.
EFI_STATUS PianoProductAcquireSimpleInit(PIANO_PRODUCT_PAYLOAD_VIEW *View,CONST VOID **Fdt OPTIONAL);
EFI_STATUS PianoProductValidateSimpleInit(CONST PIANO_PRODUCT_PAYLOAD_VIEW *View);
EFI_STATUS PianoProductReleaseSimpleInit(CONST PIANO_PRODUCT_PAYLOAD_VIEW *View);
EFI_STATUS PianoProductPayloadGetAuxOs(CONST PIANO_PRODUCT_PAYLOAD_VIEW *View,CONST VOID **Data,
  UINTN *Bytes,CONST UINT8 **Sha256);
// Cached only from a successfully validated payload; 0 Android/default,
// 1 menu, 2 Linux Stable, 3 Setup, 4 AuxiliaryOS/Windows. Remains available
// after the startup loan.
UINT32 PianoProductPayloadBootTarget(VOID);
// Cached from a validated SUNUEFI-EMBEDv1 version 3/4 handoff record. Versions
// 1 and 2 have no theme and keep the light default.
UINT32 PianoProductPayloadBootTheme(VOID);
// TRUE when the selected handoff asks Windows to use a user-installed ESP
// AuxOS override instead of the BOOT-embedded AuxOS.
BOOLEAN PianoProductPayloadBootAuxInstalled(VOID);
