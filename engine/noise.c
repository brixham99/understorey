/* noise.c - procedural building blocks: integer hashes and value noise. */
#include "noise.h"
#include <math.h>

uint32_t mgs_hash2(int x, int y, uint32_t seed) {
    uint32_t h = seed ^ 0x9E3779B9u;
    h ^= (uint32_t)x * 0x85EBCA6Bu; h = (h << 13) | (h >> 19); h *= 5u; h += 0xE6546B64u;
    h ^= (uint32_t)y * 0xC2B2AE35u; h = (h << 13) | (h >> 19); h *= 5u; h += 0xE6546B64u;
    h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return h;
}

float mgs_hashf(int x, int y, uint32_t seed) { return (mgs_hash2(x, y, seed) >> 8) * (1.0f / 16777216.0f); }

uint32_t mgs_rand(uint32_t *s) {
    uint32_t x = *s ? *s : 0x12345678u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}
float mgs_randf(uint32_t *s) { return (mgs_rand(s) >> 8) * (1.0f / 16777216.0f); }
float mgs_randr(uint32_t *s, float lo, float hi) { return lo + (hi - lo) * mgs_randf(s); }

static inline int wrapi(int v, int p) { v %= p; return v < 0 ? v + p : v; }

float mgs_vnoise2(float x, float y, int period, uint32_t seed) {
    float fx = floorf(x), fy = floorf(y);
    int ix = (int)fx, iy = (int)fy;
    float tx = x - fx, ty = y - fy;
    tx = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);   /* quintic fade */
    ty = ty * ty * ty * (ty * (ty * 6.0f - 15.0f) + 10.0f);
    int x0 = wrapi(ix, period), x1 = wrapi(ix + 1, period);
    int y0 = wrapi(iy, period), y1 = wrapi(iy + 1, period);
    float a = mgs_hashf(x0, y0, seed), b = mgs_hashf(x1, y0, seed);
    float c = mgs_hashf(x0, y1, seed), d = mgs_hashf(x1, y1, seed);
    float ab = a + (b - a) * tx, cd = c + (d - c) * tx;
    return ab + (cd - ab) * ty;
}

float mgs_fbm2(float x, float y, int octaves, int period, uint32_t seed) {
    float sum = 0, amp = 0.5f, norm = 0;
    for (int o = 0; o < octaves; o++) {
        sum += amp * mgs_vnoise2(x, y, period, seed + (uint32_t)o * 1013u);
        norm += amp; amp *= 0.5f; x *= 2.0f; y *= 2.0f; period *= 2;
    }
    return sum / norm;
}
