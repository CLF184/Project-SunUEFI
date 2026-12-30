// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ProductHandoffTheme.h"

STATIC UINT32 Le32(CONST UINT8 *Bytes) {
  return (UINT32)Bytes[0] | ((UINT32)Bytes[1] << 8) |
         ((UINT32)Bytes[2] << 16) | ((UINT32)Bytes[3] << 24);
}

STATIC UINT64 Le64(CONST UINT8 *Bytes) {
  return (UINT64)Le32(Bytes) | ((UINT64)Le32(Bytes + 4) << 32);
}

BOOLEAN PianoProductHandoffThemeIsDark(CONST VOID *Record) {
  STATIC CONST UINT8 Magic[16] = "SUNUEFI-EMBEDv1";
  CONST UINT8 *Bytes = Record;
  if (Bytes == NULL) return FALSE;
  for (UINTN Index = 0; Index < ARRAY_SIZE(Magic); ++Index)
    if (Bytes[Index] != Magic[Index]) return FALSE;
  return ((Le32(Bytes + 16) == 3 && Le32(Bytes + 20) == 72) ||
          (Le32(Bytes + 16) == 4 && Le32(Bytes + 20) == 80)) &&
         Le64(Bytes + 64) == 1;
}
