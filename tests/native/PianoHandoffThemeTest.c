// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../../uefi/components/product-support/Library/ProductBootManagerLib/ProductHandoffTheme.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(VOID) {
  UINT8 Record[80] = {0};
  memcpy(Record, "SUNUEFI-EMBEDv1", 16);
  Record[16] = 3;
  Record[20] = 72;
  Record[64] = 1;
  assert(PianoProductHandoffThemeIsDark(Record));
  Record[68] = 1;
  assert(!PianoProductHandoffThemeIsDark(Record));
  Record[68] = 0;
  Record[16] = 4;
  Record[20] = 80;
  assert(PianoProductHandoffThemeIsDark(Record));
  Record[20] = 72;
  assert(!PianoProductHandoffThemeIsDark(Record));
  Record[20] = 80;
  Record[16] = 3;
  Record[20] = 72;
  Record[64] = 0;
  assert(!PianoProductHandoffThemeIsDark(Record));
  Record[64] = 2;
  assert(!PianoProductHandoffThemeIsDark(Record));
  Record[64] = 1;
  Record[16] = 2;
  assert(!PianoProductHandoffThemeIsDark(Record));
  Record[16] = 3;
  Record[20] = 64;
  assert(!PianoProductHandoffThemeIsDark(Record));
  Record[20] = 72;
  Record[0] = 0;
  assert(!PianoProductHandoffThemeIsDark(Record));
  assert(!PianoProductHandoffThemeIsDark(NULL));
  puts("Handoff theme record: dark, light, invalid and legacy rejection passed");
  return 0;
}
