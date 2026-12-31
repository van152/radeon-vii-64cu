#ifndef R7_FP_REFERENCE_H
#define R7_FP_REFERENCE_H
#include <stdint.h>

/* Exact integer significands, round to nearest with ties to even. This is
   specific to the bounded, normal inputs in fp_census.c, not a general FMA. */
static inline uint64_t rounded_sig(uint64_t x, unsigned shift) {
    uint64_t hi = x >> shift, rem = x - (hi << shift);
    uint64_t half = UINT64_C(1) << (shift - 1);
    return hi + (rem > half || (rem == half && (hi & 1)));
}

/* x is a positive multiple of 2^(-2p), with magnitude in [0.5, 4.5]. */
static inline uint32_t encode_mag(uint64_t x, unsigned p, unsigned bias) {
    unsigned top = 63u - (unsigned)__builtin_clzll(x);
    unsigned exp = top + bias - 2*p;
    /* Add instead of OR to propagate a carry from significand rounding. */
    return ((exp - 1u) << p) + (uint32_t)rounded_sig(x, top - p);
}

struct fp_result { uint32_t fused, split; };
static inline struct fp_result reference(uint32_t i, uint32_t v, unsigned p) {
    const uint32_t unit = 1u << p, frac = unit - 1u;
    uint64_t a = unit + (v & frac);
    uint64_t b = unit + (((i + 1u) * 0x9e3779b1u) & frac);
    uint64_t product = a * b, half = UINT64_C(1) << (2*p - 1);
    unsigned shift = 63u - (unsigned)__builtin_clzll(product) - p;
    uint64_t split = rounded_sig(product, shift) << shift;
    unsigned bias = p == 23 ? 127 : 15;
    uint32_t sign = ((i >> 1) & 1u) << (p == 23 ? 31 : 15);
    int subtract = ((i >> 1) ^ i) & 1u;
    uint64_t fused = subtract ? product - half : product + half;
    split = subtract ? split - half : split + half;
    return (struct fp_result){ sign | encode_mag(fused, p, bias),
                               sign | encode_mag(split, p, bias) };
}
#endif
