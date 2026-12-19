#ifndef PIANO_FAST_OPS_H
#define PIANO_FAST_OPS_H

/*
 * AArch64 software-rendering kernels used by the product GUI.
 * They are exact replacements for LVGL's O0 scalar loops: every output byte
 * follows the original color mix and memory-operation semantics.
 */
#if defined(__aarch64__) && defined(__GNUC__)

typedef __UINT8_TYPE__ piano_fast_u8;
typedef __UINT32_TYPE__ piano_fast_u32;
typedef __UINT64_TYPE__ piano_fast_u64;
typedef __SIZE_TYPE__ piano_fast_size;

#define PIANO_FAST_ALWAYS_INLINE static inline __attribute__((always_inline))
#define PIANO_FAST_ROW_INLINE static inline

PIANO_FAST_ALWAYS_INLINE piano_fast_u32 piano_fast_mix32(
    piano_fast_u32 c1, piano_fast_u32 c2, piano_fast_u8 mix)
{
    piano_fast_u64 a = c1, b = c2, m = mix, div = 0x8081u;
    piano_fast_u32 out;
    __asm__ volatile(
        "fmov d0, %1\n\t"
        "fmov d1, %2\n\t"
        "ushll v0.8h, v0.8b, #0\n\t"
        "ushll v1.8h, v1.8b, #0\n\t"
        "dup v2.4h, %w3\n\t"
        "movi v3.4h, #0xff\n\t"
        "sub v3.4h, v3.4h, v2.4h\n\t"
        "mul v0.4h, v0.4h, v2.4h\n\t"
        "mul v1.4h, v1.4h, v3.4h\n\t"
        "add v0.4h, v0.4h, v1.4h\n\t"
        "dup v4.4h, %w4\n\t"
        "umull v1.4s, v0.4h, v4.4h\n\t"
        "ushr v1.4s, v1.4s, #23\n\t"
        "xtn v1.4h, v1.4s\n\t"
        "xtn v1.8b, v1.8h\n\t"
        "fmov %w0, s1\n\t"
        "orr %w0, %w0, #0xff000000\n\t"
        : "=&r"(out)
        : "r"(a), "r"(b), "r"(m), "r"(div)
        : "v0", "v1", "v2", "v3", "v4");
    return out;
}

PIANO_FAST_ALWAYS_INLINE void piano_fast_fill32(
    void *dst, piano_fast_u32 color, piano_fast_u32 count)
{
    piano_fast_u64 p = (piano_fast_u64)(__UINTPTR_TYPE__)dst;
    piano_fast_u64 n = count;
    piano_fast_u64 pair = (piano_fast_u64)color | ((piano_fast_u64)color << 32);
    __asm__ volatile(
        "cbz %1, 90f\n\t"
        "tst %0, #4\n\t"
        "b.eq 10f\n\t"
        "str %w2, [%0], #4\n\t"
        "sub %1, %1, #1\n\t"
        "cbz %1, 90f\n\t"
        "10:\n\t"
        "cmp %1, #16\n\t"
        "b.lo 12f\n\t"
        "11:\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "sub %1, %1, #16\n\t"
        "cmp %1, #16\n\t"
        "b.hs 11b\n\t"
        "12:\n\t"
        "cmp %1, #4\n\t"
        "b.lo 13f\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "sub %1, %1, #4\n\t"
        "b 12b\n\t"
        "13:\n\t"
        "cbz %1, 90f\n\t"
        "14:\n\t"
        "str %w2, [%0], #4\n\t"
        "sub %1, %1, #1\n\t"
        "cbnz %1, 14b\n\t"
        "90:\n\t"
        : "+r"(p), "+r"(n)
        : "r"(pair)
        : "cc", "memory");
}

PIANO_FAST_ALWAYS_INLINE void piano_fast_memset(
    void *dst, piano_fast_u8 value, piano_fast_size len)
{
    piano_fast_u64 p = (piano_fast_u64)(__UINTPTR_TYPE__)dst;
    piano_fast_u64 n = len;
    piano_fast_u64 pattern = (piano_fast_u64)value * 0x0101010101010101ULL;
    __asm__ volatile(
        "cbz %1, 90f\n\t"
        "tst %0, #7\n\t"
        "b.eq 10f\n\t"
        "11:\n\t"
        "strb %w2, [%0], #1\n\t"
        "sub %1, %1, #1\n\t"
        "cbz %1, 90f\n\t"
        "tst %0, #7\n\t"
        "b.ne 11b\n\t"
        "10:\n\t"
        "cmp %1, #64\n\t"
        "b.lo 13f\n\t"
        "12:\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "sub %1, %1, #64\n\t"
        "cmp %1, #64\n\t"
        "b.hs 12b\n\t"
        "13:\n\t"
        "cmp %1, #16\n\t"
        "b.lo 15f\n\t"
        "14:\n\t"
        "stp %2, %2, [%0], #16\n\t"
        "sub %1, %1, #16\n\t"
        "cmp %1, #16\n\t"
        "b.hs 14b\n\t"
        "15:\n\t"
        "cmp %1, #8\n\t"
        "b.lo 16f\n\t"
        "str %2, [%0], #8\n\t"
        "sub %1, %1, #8\n\t"
        "16:\n\t"
        "cmp %1, #4\n\t"
        "b.lo 17f\n\t"
        "str %w2, [%0], #4\n\t"
        "sub %1, %1, #4\n\t"
        "17:\n\t"
        "cbz %1, 90f\n\t"
        "18:\n\t"
        "strb %w2, [%0], #1\n\t"
        "sub %1, %1, #1\n\t"
        "cbnz %1, 18b\n\t"
        "90:\n\t"
        : "+r"(p), "+r"(n)
        : "r"(pattern)
        : "cc", "memory");
}

PIANO_FAST_ALWAYS_INLINE void piano_fast_memcpy(
    void *dst, const void *src, piano_fast_size len)
{
    piano_fast_u64 d = (piano_fast_u64)(__UINTPTR_TYPE__)dst;
    piano_fast_u64 s = (piano_fast_u64)(__UINTPTR_TYPE__)src;
    piano_fast_u64 n = len, align, t0, t1;
    __asm__ volatile(
        "cbz %2, 90f\n\t"
        "orr %3, %0, %1\n\t"
        "tst %3, #7\n\t"
        "b.ne 50f\n\t"
        "cmp %2, #64\n\t"
        "b.lo 12f\n\t"
        "10:\n\t"
        "ldp %4, %5, [%1], #16\n\t"
        "stp %4, %5, [%0], #16\n\t"
        "ldp %4, %5, [%1], #16\n\t"
        "stp %4, %5, [%0], #16\n\t"
        "ldp %4, %5, [%1], #16\n\t"
        "stp %4, %5, [%0], #16\n\t"
        "ldp %4, %5, [%1], #16\n\t"
        "stp %4, %5, [%0], #16\n\t"
        "sub %2, %2, #64\n\t"
        "cmp %2, #64\n\t"
        "b.hs 10b\n\t"
        "12:\n\t"
        "cmp %2, #16\n\t"
        "b.lo 13f\n\t"
        "11:\n\t"
        "ldp %4, %5, [%1], #16\n\t"
        "stp %4, %5, [%0], #16\n\t"
        "sub %2, %2, #16\n\t"
        "cmp %2, #16\n\t"
        "b.hs 11b\n\t"
        "13:\n\t"
        "cmp %2, #8\n\t"
        "b.lo 14f\n\t"
        "ldr %4, [%1], #8\n\t"
        "str %4, [%0], #8\n\t"
        "sub %2, %2, #8\n\t"
        "14:\n\t"
        "cbz %2, 90f\n\t"
        "15:\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "sub %2, %2, #1\n\t"
        "cbnz %2, 15b\n\t"
        "b 90f\n\t"
        "50:\n\t"
        "tst %3, #3\n\t"
        "b.ne 80f\n\t"
        "cmp %2, #32\n\t"
        "b.lo 52f\n\t"
        "51:\n\t"
        "ldp %w4, %w5, [%1], #8\n\t"
        "stp %w4, %w5, [%0], #8\n\t"
        "ldp %w4, %w5, [%1], #8\n\t"
        "stp %w4, %w5, [%0], #8\n\t"
        "ldp %w4, %w5, [%1], #8\n\t"
        "stp %w4, %w5, [%0], #8\n\t"
        "ldp %w4, %w5, [%1], #8\n\t"
        "stp %w4, %w5, [%0], #8\n\t"
        "sub %2, %2, #32\n\t"
        "cmp %2, #32\n\t"
        "b.hs 51b\n\t"
        "52:\n\t"
        "cmp %2, #8\n\t"
        "b.lo 54f\n\t"
        "53:\n\t"
        "ldp %w4, %w5, [%1], #8\n\t"
        "stp %w4, %w5, [%0], #8\n\t"
        "sub %2, %2, #8\n\t"
        "cmp %2, #8\n\t"
        "b.hs 53b\n\t"
        "54:\n\t"
        "cmp %2, #4\n\t"
        "b.lo 55f\n\t"
        "ldr %w4, [%1], #4\n\t"
        "str %w4, [%0], #4\n\t"
        "sub %2, %2, #4\n\t"
        "55:\n\t"
        "cbz %2, 90f\n\t"
        "56:\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "sub %2, %2, #1\n\t"
        "cbnz %2, 56b\n\t"
        "b 90f\n\t"
        "80:\n\t"
        "cmp %2, #8\n\t"
        "b.lo 84f\n\t"
        "81:\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "sub %2, %2, #8\n\t"
        "cmp %2, #8\n\t"
        "b.hs 81b\n\t"
        "84:\n\t"
        "cbz %2, 90f\n\t"
        "85:\n\t"
        "ldrb %w4, [%1], #1\n\t"
        "strb %w4, [%0], #1\n\t"
        "sub %2, %2, #1\n\t"
        "cbnz %2, 85b\n\t"
        "90:\n\t"
        : "+r"(d), "+r"(s), "+r"(n), "=&r"(align), "=&r"(t0), "=&r"(t1)
        :
        : "cc", "memory");
}

PIANO_FAST_ROW_INLINE void piano_fast_fill_alpha_row(
    piano_fast_u32 *dst, piano_fast_u32 color,
    piano_fast_u32 width, piano_fast_u8 opa)
{
    piano_fast_u64 p = (piano_fast_u64)(__UINTPTR_TYPE__)dst;
    piano_fast_u64 n = width;
    piano_fast_u64 c = color, m = opa, div = 0x8081u, alpha = 0xff000000u;
    __asm__ volatile(
        "dup v0.4s, %w2\n\t"
        "dup v4.4s, %w5\n\t"
        "dup v5.8h, %w4\n\t"
        "dup v6.8h, %w3\n\t"
        "movi v7.8h, #0xff\n\t"
        "sub v7.8h, v7.8h, v6.8h\n\t"
        "ushll v8.8h, v0.8b, #0\n\t"
        "ushll2 v10.8h, v0.16b, #0\n\t"
        "mul v8.8h, v8.8h, v6.8h\n\t"
        "mul v10.8h, v10.8h, v6.8h\n\t"
        "cmp %1, #4\n\t"
        "b.lo 12f\n\t"
        "10:\n\t"
        "ldr q1, [%0]\n\t"
        "ushll v2.8h, v1.8b, #0\n\t"
        "ushll2 v3.8h, v1.16b, #0\n\t"
        "mul v2.8h, v2.8h, v7.8h\n\t"
        "mul v3.8h, v3.8h, v7.8h\n\t"
        "add v2.8h, v2.8h, v8.8h\n\t"
        "add v3.8h, v3.8h, v10.8h\n\t"
        "umull v11.4s, v2.4h, v5.4h\n\t"
        "umull2 v12.4s, v2.8h, v5.8h\n\t"
        "umull v13.4s, v3.4h, v5.4h\n\t"
        "umull2 v14.4s, v3.8h, v5.8h\n\t"
        "ushr v11.4s, v11.4s, #23\n\t"
        "ushr v12.4s, v12.4s, #23\n\t"
        "ushr v13.4s, v13.4s, #23\n\t"
        "ushr v14.4s, v14.4s, #23\n\t"
        "xtn v2.4h, v11.4s\n\t"
        "xtn2 v2.8h, v12.4s\n\t"
        "xtn v3.4h, v13.4s\n\t"
        "xtn2 v3.8h, v14.4s\n\t"
        "xtn v11.8b, v2.8h\n\t"
        "xtn2 v11.16b, v3.8h\n\t"
        "orr v11.16b, v11.16b, v4.16b\n\t"
        "str q11, [%0], #16\n\t"
        "sub %1, %1, #4\n\t"
        "cmp %1, #4\n\t"
        "b.hs 10b\n\t"
        "12:\n\t"
        "cbz %1, 90f\n\t"
        "13:\n\t"
        "ldr s1, [%0]\n\t"
        "ushll v2.8h, v1.8b, #0\n\t"
        "mul v2.8h, v2.8h, v7.8h\n\t"
        "add v2.8h, v2.8h, v8.8h\n\t"
        "umull v11.4s, v2.4h, v5.4h\n\t"
        "ushr v11.4s, v11.4s, #23\n\t"
        "xtn v11.4h, v11.4s\n\t"
        "xtn v11.8b, v11.8h\n\t"
        "orr v11.8b, v11.8b, v4.8b\n\t"
        "str s11, [%0], #4\n\t"
        "sub %1, %1, #1\n\t"
        "cbnz %1, 13b\n\t"
        "90:\n\t"
        : "+r"(p), "+r"(n)
        : "r"(c), "r"(m), "r"(div), "r"(alpha)
        : "cc", "memory", "v0", "v1", "v2", "v3", "v4", "v5", "v6",
          "v7", "v8", "v10", "v11", "v12", "v13", "v14");
}

PIANO_FAST_ROW_INLINE void piano_fast_map_alpha_row(
    piano_fast_u32 *dst, const piano_fast_u32 *src,
    piano_fast_u32 width, piano_fast_u8 opa)
{
    piano_fast_u64 d = (piano_fast_u64)(__UINTPTR_TYPE__)dst;
    piano_fast_u64 s = (piano_fast_u64)(__UINTPTR_TYPE__)src;
    piano_fast_u64 n = width;
    piano_fast_u64 m = opa, div = 0x8081u, alpha = 0xff000000u;
    __asm__ volatile(
        "dup v4.4s, %w5\n\t"
        "dup v5.8h, %w4\n\t"
        "dup v6.8h, %w3\n\t"
        "movi v7.8h, #0xff\n\t"
        "sub v7.8h, v7.8h, v6.8h\n\t"
        "cmp %2, #4\n\t"
        "b.lo 12f\n\t"
        "10:\n\t"
        "ldr q0, [%1], #16\n\t"
        "ldr q1, [%0]\n\t"
        "ushll v2.8h, v0.8b, #0\n\t"
        "ushll2 v3.8h, v0.16b, #0\n\t"
        "ushll v8.8h, v1.8b, #0\n\t"
        "ushll2 v9.8h, v1.16b, #0\n\t"
        "mul v2.8h, v2.8h, v6.8h\n\t"
        "mul v3.8h, v3.8h, v6.8h\n\t"
        "mul v8.8h, v8.8h, v7.8h\n\t"
        "mul v9.8h, v9.8h, v7.8h\n\t"
        "add v2.8h, v2.8h, v8.8h\n\t"
        "add v3.8h, v3.8h, v9.8h\n\t"
        "umull v10.4s, v2.4h, v5.4h\n\t"
        "umull2 v11.4s, v2.8h, v5.8h\n\t"
        "umull v12.4s, v3.4h, v5.4h\n\t"
        "umull2 v13.4s, v3.8h, v5.8h\n\t"
        "ushr v10.4s, v10.4s, #23\n\t"
        "ushr v11.4s, v11.4s, #23\n\t"
        "ushr v12.4s, v12.4s, #23\n\t"
        "ushr v13.4s, v13.4s, #23\n\t"
        "xtn v2.4h, v10.4s\n\t"
        "xtn2 v2.8h, v11.4s\n\t"
        "xtn v3.4h, v12.4s\n\t"
        "xtn2 v3.8h, v13.4s\n\t"
        "xtn v10.8b, v2.8h\n\t"
        "xtn2 v10.16b, v3.8h\n\t"
        "orr v10.16b, v10.16b, v4.16b\n\t"
        "str q10, [%0], #16\n\t"
        "sub %2, %2, #4\n\t"
        "cmp %2, #4\n\t"
        "b.hs 10b\n\t"
        "12:\n\t"
        "cbz %2, 90f\n\t"
        "13:\n\t"
        "ldr s0, [%1], #4\n\t"
        "ldr s1, [%0]\n\t"
        "ushll v2.8h, v0.8b, #0\n\t"
        "ushll v8.8h, v1.8b, #0\n\t"
        "mul v2.8h, v2.8h, v6.8h\n\t"
        "mul v8.8h, v8.8h, v7.8h\n\t"
        "add v2.8h, v2.8h, v8.8h\n\t"
        "umull v10.4s, v2.4h, v5.4h\n\t"
        "ushr v10.4s, v10.4s, #23\n\t"
        "xtn v10.4h, v10.4s\n\t"
        "xtn v10.8b, v10.8h\n\t"
        "orr v10.8b, v10.8b, v4.8b\n\t"
        "str s10, [%0], #4\n\t"
        "sub %2, %2, #1\n\t"
        "cbnz %2, 13b\n\t"
        "90:\n\t"
        : "+r"(d), "+r"(s), "+r"(n)
        : "r"(m), "r"(div), "r"(alpha)
        : "cc", "memory", "v0", "v1", "v2", "v3", "v4", "v5", "v6",
          "v7", "v8", "v9", "v10", "v11", "v12", "v13");
}

PIANO_FAST_ROW_INLINE void piano_fast_fill_mask_row(
    piano_fast_u32 *dst, piano_fast_u32 color, const piano_fast_u8 *mask,
    piano_fast_u32 width, piano_fast_u8 opa)
{
    piano_fast_u64 p = (piano_fast_u64)(__UINTPTR_TYPE__)dst;
    piano_fast_u64 mp = (piano_fast_u64)(__UINTPTR_TYPE__)mask;
    piano_fast_u64 n = width, mk;
    piano_fast_u64 c = color, m = opa, div = 0x8081u, alpha = 0xff000000u;
    __asm__ volatile(
        "dup v0.4s, %w4\n\t"
        "dup v4.4s, %w7\n\t"
        "dup v5.8h, %w6\n\t"
        "ushll v8.8h, v0.8b, #0\n\t"
        "cbz %2, 90f\n\t"
        "cbz %5, 50f\n\t"
        "20:\n\t"
        "ldrb %w3, [%1], #1\n\t"
        "cbz %w3, 22f\n\t"
        "cmp %w3, #255\n\t"
        "b.eq 21f\n\t"
        "mul %w3, %w3, %w5\n\t"
        "lsr %w3, %w3, #8\n\t"
        "b 25f\n\t"
        "21:\n\t"
        "mov %w3, %w5\n\t"
        "25:\n\t"
        "dup v6.4h, %w3\n\t"
        "movi v7.4h, #0xff\n\t"
        "sub v7.4h, v7.4h, v6.4h\n\t"
        "ldr s1, [%0]\n\t"
        "ushll v3.8h, v1.8b, #0\n\t"
        "mul v3.4h, v3.4h, v7.4h\n\t"
        "mul v2.4h, v8.4h, v6.4h\n\t"
        "add v2.4h, v2.4h, v3.4h\n\t"
        "umull v9.4s, v2.4h, v5.4h\n\t"
        "ushr v9.4s, v9.4s, #23\n\t"
        "xtn v9.4h, v9.4s\n\t"
        "xtn v9.8b, v9.8h\n\t"
        "orr v9.8b, v9.8b, v4.8b\n\t"
        "str s9, [%0], #4\n\t"
        "b 23f\n\t"
        "22:\n\t"
        "add %0, %0, #4\n\t"
        "23:\n\t"
        "sub %2, %2, #1\n\t"
        "cbnz %2, 20b\n\t"
        "b 90f\n\t"
        "50:\n\t"
        "51:\n\t"
        "ldrb %w3, [%1], #1\n\t"
        "cbz %w3, 52f\n\t"
        "cmp %w3, #255\n\t"
        "b.eq 54f\n\t"
        "dup v6.4h, %w3\n\t"
        "movi v7.4h, #0xff\n\t"
        "sub v7.4h, v7.4h, v6.4h\n\t"
        "ldr s1, [%0]\n\t"
        "ushll v3.8h, v1.8b, #0\n\t"
        "mul v3.4h, v3.4h, v7.4h\n\t"
        "mul v2.4h, v8.4h, v6.4h\n\t"
        "add v2.4h, v2.4h, v3.4h\n\t"
        "umull v9.4s, v2.4h, v5.4h\n\t"
        "ushr v9.4s, v9.4s, #23\n\t"
        "xtn v9.4h, v9.4s\n\t"
        "xtn v9.8b, v9.8h\n\t"
        "orr v9.8b, v9.8b, v4.8b\n\t"
        "str s9, [%0], #4\n\t"
        "b 55f\n\t"
        "54:\n\t"
        "str %w4, [%0], #4\n\t"
        "b 55f\n\t"
        "52:\n\t"
        "add %0, %0, #4\n\t"
        "55:\n\t"
        "sub %2, %2, #1\n\t"
        "cbnz %2, 51b\n\t"
        "90:\n\t"
        : "+r"(p), "+r"(mp), "+r"(n), "=&r"(mk)
        : "r"(c), "r"(m), "r"(div), "r"(alpha)
        : "cc", "memory", "v0", "v1", "v2", "v3", "v4", "v5", "v6",
          "v7", "v8", "v9");
}

PIANO_FAST_ROW_INLINE void piano_fast_map_mask_row(
    piano_fast_u32 *dst, const piano_fast_u32 *src, const piano_fast_u8 *mask,
    piano_fast_u32 width, piano_fast_u8 opa)
{
    piano_fast_u64 d = (piano_fast_u64)(__UINTPTR_TYPE__)dst;
    piano_fast_u64 s = (piano_fast_u64)(__UINTPTR_TYPE__)src;
    piano_fast_u64 mp = (piano_fast_u64)(__UINTPTR_TYPE__)mask;
    piano_fast_u64 n = width, mk;
    piano_fast_u64 m = opa, div = 0x8081u, alpha = 0xff000000u;
    __asm__ volatile(
        "dup v4.4s, %w7\n\t"
        "dup v5.8h, %w6\n\t"
        "cbz %3, 90f\n\t"
        "cbz %5, 50f\n\t"
        "20:\n\t"
        "ldrb %w4, [%2], #1\n\t"
        "cbz %w4, 22f\n\t"
        "cmp %w4, #253\n\t"
        "b.lo 21f\n\t"
        "mov %w4, %w5\n\t"
        "b 25f\n\t"
        "21:\n\t"
        "mul %w4, %w4, %w5\n\t"
        "lsr %w4, %w4, #8\n\t"
        "25:\n\t"
        "dup v6.4h, %w4\n\t"
        "movi v7.4h, #0xff\n\t"
        "sub v7.4h, v7.4h, v6.4h\n\t"
        "ldr s0, [%1], #4\n\t"
        "ldr s1, [%0]\n\t"
        "ushll v2.8h, v0.8b, #0\n\t"
        "ushll v3.8h, v1.8b, #0\n\t"
        "mul v2.4h, v2.4h, v6.4h\n\t"
        "mul v3.4h, v3.4h, v7.4h\n\t"
        "add v2.4h, v2.4h, v3.4h\n\t"
        "umull v9.4s, v2.4h, v5.4h\n\t"
        "ushr v9.4s, v9.4s, #23\n\t"
        "xtn v9.4h, v9.4s\n\t"
        "xtn v9.8b, v9.8h\n\t"
        "orr v9.8b, v9.8b, v4.8b\n\t"
        "str s9, [%0], #4\n\t"
        "b 23f\n\t"
        "22:\n\t"
        "add %0, %0, #4\n\t"
        "add %1, %1, #4\n\t"
        "23:\n\t"
        "sub %3, %3, #1\n\t"
        "cbnz %3, 20b\n\t"
        "b 90f\n\t"
        "50:\n\t"
        "51:\n\t"
        "ldrb %w4, [%2], #1\n\t"
        "cbz %w4, 52f\n\t"
        "cmp %w4, #255\n\t"
        "b.eq 54f\n\t"
        "dup v6.4h, %w4\n\t"
        "movi v7.4h, #0xff\n\t"
        "sub v7.4h, v7.4h, v6.4h\n\t"
        "ldr s0, [%1], #4\n\t"
        "ldr s1, [%0]\n\t"
        "ushll v2.8h, v0.8b, #0\n\t"
        "ushll v3.8h, v1.8b, #0\n\t"
        "mul v2.4h, v2.4h, v6.4h\n\t"
        "mul v3.4h, v3.4h, v7.4h\n\t"
        "add v2.4h, v2.4h, v3.4h\n\t"
        "umull v9.4s, v2.4h, v5.4h\n\t"
        "ushr v9.4s, v9.4s, #23\n\t"
        "xtn v9.4h, v9.4s\n\t"
        "xtn v9.8b, v9.8h\n\t"
        "orr v9.8b, v9.8b, v4.8b\n\t"
        "str s9, [%0], #4\n\t"
        "b 55f\n\t"
        "54:\n\t"
        "ldr s0, [%1], #4\n\t"
        "str s0, [%0], #4\n\t"
        "b 55f\n\t"
        "52:\n\t"
        "add %0, %0, #4\n\t"
        "add %1, %1, #4\n\t"
        "55:\n\t"
        "sub %3, %3, #1\n\t"
        "cbnz %3, 51b\n\t"
        "90:\n\t"
        : "+r"(d), "+r"(s), "+r"(mp), "+r"(n), "=&r"(mk)
        : "r"(m), "r"(div), "r"(alpha)
        : "cc", "memory", "v0", "v1", "v2", "v3", "v4", "v5", "v6",
          "v7", "v9");
}

#endif /* __aarch64__ && __GNUC__ */
#endif /* PIANO_FAST_OPS_H */
