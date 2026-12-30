/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef PIANO_BOOT_REQUEST_H
#define PIANO_BOOT_REQUEST_H
#include <stdint.h>

#define PIANO_BOOT_REQUEST_RECORD_BYTES 64U
#define PIANO_BOOT_REQUEST_PAGE_BYTES 4096U
#define PIANO_BOOT_REQUEST_PAGES_BYTES 8192U
#define PIANO_BOOT_REQUEST_THEME_OFFSET 128U
#define PIANO_BOOT_REQUEST_THEME_LIGHT 0U
#define PIANO_BOOT_REQUEST_THEME_DARK 1U
#define PIANO_BOOT_REQUEST_FLAG_AUXOS_INSTALLED 1U
#define PIANO_BOOT_REQUEST_NONE 0U
#define PIANO_BOOT_REQUEST_UEFI_MENU 1U
#define PIANO_BOOT_REQUEST_LINUX 2U
#define PIANO_BOOT_REQUEST_SETUP 3U
#define PIANO_BOOT_REQUEST_WINDOWS 4U

/* Reads one 64-byte record; its stored CRC field at 36 is treated as zero. */
uint32_t PianoBootRequestCrc32(const void *Record);
/* Pages must point to 8192 readable bytes. No write, allocation or hardware access. */
unsigned PianoBootRequestSelect(const void *Pages, const uint8_t Generation[16]);
/* Returns LIGHT/DARK from the selected page; absent or invalid theme data means LIGHT. */
unsigned PianoBootRequestSelectTheme(const void *Pages, const uint8_t Generation[16]);
/* Returns validated request flags from the selected page; absent data means 0. */
unsigned PianoBootRequestSelectFlags(const void *Pages, const uint8_t Generation[16]);
#endif
