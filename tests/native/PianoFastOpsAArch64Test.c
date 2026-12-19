/* Freestanding differential test for the real AArch64 LVGL fast kernels. */
#include "piano_fast_ops.h"

typedef __UINT8_TYPE__ u8;
typedef __UINT32_TYPE__ u32;
typedef __UINT64_TYPE__ u64;
typedef __SIZE_TYPE__ usize;

static u32 rng_state = 0x31415926u;

static u32 rng_next(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

static int same(const u8 *a, const u8 *b, usize size)
{
    for(usize i = 0; i < size; i++) {
        if(a[i] != b[i]) return 0;
    }
    return 1;
}

static u32 ref_mix(u32 c1, u32 c2, u8 mix)
{
    u32 out = 0xff000000u;
    for(u32 shift = 0; shift < 24; shift += 8) {
        u32 a = (c1 >> shift) & 0xffu;
        u32 b = (c2 >> shift) & 0xffu;
        u32 sum = a * mix + b * (255u - mix);
        out |= (((sum * 0x8081u) >> 23) & 0xffu) << shift;
    }
    return out;
}

static void ref_memcpy(void *dst, const void *src, usize len)
{
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    for(usize i = 0; i < len; i++) d[i] = s[i];
}

static void ref_memset(void *dst, u8 value, usize len)
{
    u8 *d = (u8 *)dst;
    for(usize i = 0; i < len; i++) d[i] = value;
}

static void ref_fill32(void *dst, u32 color, u32 count)
{
    u32 *d = (u32 *)dst;
    for(u32 i = 0; i < count; i++) d[i] = color;
}

static int test_mix(void)
{
    static const u32 colors[] = {
        0x00000000u, 0xff000000u, 0xffffffffu, 0x123456ffu,
        0x12345600u, 0xfedcba80u, 0x01020304u, 0x80402010u
    };
    for(u32 i = 0; i < sizeof(colors) / sizeof(colors[0]); i++) {
        for(u32 j = 0; j < sizeof(colors) / sizeof(colors[0]); j++) {
            for(u32 mix = 0; mix < 256; mix++) {
                u32 actual = piano_fast_mix32(colors[i], colors[j], (u8)mix);
                u32 expected = ref_mix(colors[i], colors[j], (u8)mix);
                if(actual != expected) return 10;
            }
        }
    }
    for(u32 i = 0; i < 20000; i++) {
        u32 c1 = rng_next(), c2 = rng_next();
        u8 mix = (u8)rng_next();
        if(piano_fast_mix32(c1, c2, mix) != ref_mix(c1, c2, mix)) return 11;
    }
    return 0;
}

static int test_memory(void)
{
    static u8 src[768];
    static u8 actual[768];
    static u8 expected[768];
    static const u32 lengths[] = {
        0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33,
        47, 63, 64, 65, 95, 127, 128, 129, 191, 255, 256
    };

    for(usize i = 0; i < sizeof(src); i++) src[i] = (u8)rng_next();
    for(u32 mask = 0; mask < 256; mask++) {
        if(piano_fast_mix32(0x89abcdefu, 0x01234567u, (u8)mask) !=
           ref_mix(0x89abcdefu, 0x01234567u, (u8)mask)) return 20;
    }

    for(u32 doff = 0; doff < 16; doff++) {
        for(u32 soff = 0; soff < 16; soff++) {
            for(u32 li = 0; li < sizeof(lengths) / sizeof(lengths[0]); li++) {
                usize len = lengths[li];
                for(usize i = 0; i < sizeof(actual); i++) {
                    actual[i] = expected[i] = (u8)(0xa5u ^ i);
                }
                piano_fast_memcpy(actual + doff + 16, src + soff + 16, len);
                ref_memcpy(expected + doff + 16, src + soff + 16, len);
                if(!same(actual, expected, sizeof(actual))) return 21;
            }
        }
    }

    for(u32 off = 0; off < 16; off++) {
        for(u32 li = 0; li < sizeof(lengths) / sizeof(lengths[0]); li++) {
            usize len = lengths[li];
            u8 value = (u8)((li * 37u + off * 11u) & 0xffu);
            for(usize i = 0; i < sizeof(actual); i++) {
                actual[i] = expected[i] = (u8)(0x5au ^ i);
            }
            piano_fast_memset(actual + off + 16, value, len);
            ref_memset(expected + off + 16, value, len);
            if(!same(actual, expected, sizeof(actual))) return 22;
        }
    }

    for(u32 off = 0; off < 16; off += 4) {
        for(u32 count = 0; count < 80; count++) {
            u32 color = rng_next() | 0xff000000u;
            for(usize i = 0; i < sizeof(actual); i++) {
                actual[i] = expected[i] = (u8)(0x3cu ^ i);
            }
            piano_fast_fill32(actual + off + 16, color, count);
            ref_fill32(expected + off + 16, color, count);
            if(!same(actual, expected, sizeof(actual))) return 23;
        }
    }
    return 0;
}

static void ref_fill_alpha(u32 *dst, u32 color, u32 width, u8 opa)
{
    for(u32 x = 0; x < width; x++) dst[x] = ref_mix(color, dst[x], opa);
}

static void ref_map_alpha(u32 *dst, const u32 *src, u32 width, u8 opa)
{
    for(u32 x = 0; x < width; x++) dst[x] = ref_mix(src[x], dst[x], opa);
}

static void ref_fill_mask(u32 *dst, u32 color, const u8 *mask, u32 width, u8 opa)
{
    for(u32 x = 0; x < width; x++) {
        u8 m = mask[x];
        if(m == 0) continue;
        if(opa == 0) {
            dst[x] = m == 255 ? color : ref_mix(color, dst[x], m);
        }
        else {
            u8 effective = m == 255 ? opa : (u8)(((u32)opa * m) >> 8);
            dst[x] = ref_mix(color, dst[x], effective);
        }
    }
}

static void ref_map_mask(u32 *dst, const u32 *src, const u8 *mask, u32 width, u8 opa)
{
    for(u32 x = 0; x < width; x++) {
        u8 m = mask[x];
        if(m == 0) continue;
        if(opa == 0) {
            dst[x] = m == 255 ? src[x] : ref_mix(src[x], dst[x], m);
        }
        else {
            u8 effective = m >= 253 ? opa : (u8)(((u32)opa * m) >> 8);
            dst[x] = ref_mix(src[x], dst[x], effective);
        }
    }
}

static int test_rows(void)
{
    static u32 src[96];
    static u32 actual[96];
    static u32 expected[96];
    static u8 mask[96];
    static const u32 widths[] = {0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 17, 31, 63, 80};
    static const u8 opacities[] = {1, 2, 3, 25, 50, 127, 204, 252};

    for(u32 trial = 0; trial < 20; trial++) {
        for(u32 i = 0; i < 96; i++) {
            src[i] = rng_next();
            actual[i] = expected[i] = rng_next();
            u8 r = (u8)rng_next();
            mask[i] = (i % 11 == 0) ? 0 : (i % 13 == 0) ? 255 : (i % 17 == 0) ? 253 : r;
        }
        u32 color = rng_next() | 0xff000000u;
        for(u32 wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
            u32 width = widths[wi];
            for(u32 oi = 0; oi < sizeof(opacities) / sizeof(opacities[0]); oi++) {
                u8 opa = opacities[oi];

                for(u32 i = 0; i < 96; i++) expected[i] = actual[i] = (u32)rng_next();
                piano_fast_fill_alpha_row(actual, color, width, opa);
                ref_fill_alpha(expected, color, width, opa);
                if(!same((const u8 *)actual, (const u8 *)expected, sizeof(actual))) return 30;

                for(u32 i = 0; i < 96; i++) expected[i] = actual[i] = (u32)rng_next();
                piano_fast_map_alpha_row(actual, src, width, opa);
                ref_map_alpha(expected, src, width, opa);
                if(!same((const u8 *)actual, (const u8 *)expected, sizeof(actual))) return 31;

                for(u32 i = 0; i < 96; i++) expected[i] = actual[i] = (u32)rng_next();
                piano_fast_fill_mask_row(actual, color, mask, width, opa);
                ref_fill_mask(expected, color, mask, width, opa);
                if(!same((const u8 *)actual, (const u8 *)expected, sizeof(actual))) return 32;

                for(u32 i = 0; i < 96; i++) expected[i] = actual[i] = (u32)rng_next();
                piano_fast_map_mask_row(actual, src, mask, width, opa);
                ref_map_mask(expected, src, mask, width, opa);
                if(!same((const u8 *)actual, (const u8 *)expected, sizeof(actual))) return 33;
            }

            for(u32 i = 0; i < 96; i++) expected[i] = actual[i] = (u32)rng_next();
            piano_fast_fill_mask_row(actual, color, mask, width, 0);
            ref_fill_mask(expected, color, mask, width, 0);
            if(!same((const u8 *)actual, (const u8 *)expected, sizeof(actual))) return 34;

            for(u32 i = 0; i < 96; i++) expected[i] = actual[i] = (u32)rng_next();
            piano_fast_map_mask_row(actual, src, mask, width, 0);
            ref_map_mask(expected, src, mask, width, 0);
            if(!same((const u8 *)actual, (const u8 *)expected, sizeof(actual))) return 35;
        }
    }
    return 0;
}

static int run_tests(void)
{
    int rc = test_mix();
    if(rc) return rc;
    rc = test_memory();
    if(rc) return rc;
    return test_rows();
}

__attribute__((noreturn)) void _start(void)
{
    register u64 x0 __asm__("x0") = (u64)run_tests();
    register u64 x8 __asm__("x8") = 93; /* Linux exit */
    __asm__ volatile("svc #0" : : "r"(x0), "r"(x8) : "memory");
    __builtin_unreachable();
}
