/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "BootRequest.h"

static uint32_t Le32(const uint8_t *P) {
  return (uint32_t)P[0] | ((uint32_t)P[1] << 8) | ((uint32_t)P[2] << 16) | ((uint32_t)P[3] << 24);
}
static uint64_t Le64(const uint8_t *P) { return Le32(P) | ((uint64_t)Le32(P + 4) << 32); }
static int Equal(const uint8_t *A, const uint8_t *B, unsigned N) {
  for (unsigned I = 0; I < N; ++I) if (A[I] != B[I]) return 0;
  return 1;
}

uint32_t PianoBootRequestCrc32(const void *Record) {
  const uint8_t *P = Record;
  uint32_t Crc = UINT32_MAX;
  unsigned I, Bit;
  if (!P) return 0;
  for (I = 0; I < PIANO_BOOT_REQUEST_RECORD_BYTES; ++I) {
    Crc ^= I >= 36 && I < 40 ? 0 : P[I];
    for (Bit = 0; Bit < 8; ++Bit) Crc = (Crc >> 1) ^ (0xEDB88320U & (0U - (Crc & 1U)));
  }
  return ~Crc;
}

typedef struct {
  int Valid;
  uint64_t Sequence;
  unsigned Target;
  unsigned Theme, Flags;
} REQUEST_RECORD;

static int ValidTheme(const uint8_t *P, const uint8_t Generation[16], uint64_t Sequence,
                      unsigned *Theme, unsigned *Flags) {
  static const uint8_t Magic[16] = "SUNUEFI-THEME1";
  if (!Equal(P, Magic, sizeof(Magic)) || Le32(P + 16) != 1 ||
      Le32(P + 20) != PIANO_BOOT_REQUEST_RECORD_BYTES ||
      Le64(P + 24) != Sequence || Le32(P + 32) > PIANO_BOOT_REQUEST_THEME_DARK ||
      Le32(P + 56) > PIANO_BOOT_REQUEST_FLAG_AUXOS_INSTALLED || Le32(P + 60) != 0 ||
      Le32(P + 36) != PianoBootRequestCrc32(P) ||
      !Equal(P + 40, Generation, 16)) return 0;
  *Theme = Le32(P + 32);
  *Flags = Le32(P + 56);
  return 1;
}

static REQUEST_RECORD Read(const uint8_t *P, const uint8_t Generation[16]) {
  static const uint8_t Magic[16] = "SUNUEFI-NEXTv1";
  unsigned I, Nonzero = 0;
  REQUEST_RECORD R = {0};
  for (I = 0; I < 16; ++I) {
    if (P[I] != Magic[I] || P[40 + I] != Generation[I]) return R;
    Nonzero |= Generation[I];
  }
  if (!Nonzero || Le32(P + 16) != 1 || Le32(P + 20) != PIANO_BOOT_REQUEST_RECORD_BYTES ||
      Le32(P + 32) > PIANO_BOOT_REQUEST_WINDOWS || Le32(P + 36) != PianoBootRequestCrc32(P)) return R;
  for (I = 56; I < PIANO_BOOT_REQUEST_RECORD_BYTES; ++I) if (P[I]) return R;
  R.Sequence = Le64(P + 24); R.Target = Le32(P + 32); R.Valid = 1;
  if (!ValidTheme(P + PIANO_BOOT_REQUEST_THEME_OFFSET, Generation, R.Sequence, &R.Theme, &R.Flags)) {
    R.Theme = PIANO_BOOT_REQUEST_THEME_LIGHT; R.Flags = 0;
  }
  return R;
}

static int Select(const void *Pages, const uint8_t Generation[16], REQUEST_RECORD *Result) {
  const uint8_t *P = Pages;
  REQUEST_RECORD First, Second;
  if (!P || !Generation) return 0;
  First = Read(P, Generation);
  Second = Read(P + PIANO_BOOT_REQUEST_PAGE_BYTES, Generation);
  if (!First.Valid) {
    if (!Second.Valid) return 0;
    *Result = Second;
    return 1;
  }
  if (!Second.Valid) {
    *Result = First;
    return 1;
  }
  if (First.Sequence == Second.Sequence) {
    if (First.Target != Second.Target) return 0;
    *Result = First;
    if (First.Theme != Second.Theme) Result->Theme = PIANO_BOOT_REQUEST_THEME_LIGHT;
    if (First.Flags != Second.Flags) Result->Flags = 0;
    return 1;
  }
  *Result = First.Sequence > Second.Sequence ? First : Second;
  return 1;
}

unsigned PianoBootRequestSelect(const void *Pages, const uint8_t Generation[16]) {
  REQUEST_RECORD R;
  return Select(Pages, Generation, &R) ? R.Target : PIANO_BOOT_REQUEST_NONE;
}

unsigned PianoBootRequestSelectTheme(const void *Pages, const uint8_t Generation[16]) {
  REQUEST_RECORD R;
  return Select(Pages, Generation, &R) ? R.Theme : PIANO_BOOT_REQUEST_THEME_LIGHT;
}

unsigned PianoBootRequestSelectFlags(const void *Pages, const uint8_t Generation[16]) {
  REQUEST_RECORD R;
  return Select(Pages, Generation, &R) ? R.Flags : 0;
}
