/* noise.h - hashing, PRNG and tileable value noise / fBm. */
#ifndef MGS_NOISE_H
#define MGS_NOISE_H
#include <stdint.h>

uint32_t mgs_hash2(int x, int y, uint32_t seed);
float    mgs_hashf(int x, int y, uint32_t seed);            /* 0..1 */
uint32_t mgs_rand(uint32_t *state);                          /* xorshift32 */
float    mgs_randf(uint32_t *state);                         /* 0..1 */
float    mgs_randr(uint32_t *state, float lo, float hi);
/* Value noise in 0..1. The lattice repeats every `period` units (period > 0). */
float    mgs_vnoise2(float x, float y, int period, uint32_t seed);
/* Fractal sum of value noise, ~0..1, tileable with base `period`. */
float    mgs_fbm2(float x, float y, int octaves, int period, uint32_t seed);

#endif
