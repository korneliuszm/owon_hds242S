// The model tests' own random numbers, the same on every machine (rand()'s differ): xorshift32, its seed from the
// environment's TEST_SEED, else 1
#ifndef TEST_RAND_H
#define TEST_RAND_H

#include <stdint.h>
#include <stdlib.h>

static inline uint32_t test_rand(void) {
    static uint32_t x;
    if (!x) {
        const char *seed = getenv("TEST_SEED");
        x = (uint32_t)(seed ? strtoul(seed, NULL, 0) : 1UL) * 2654435761U;  // neighbouring seeds far apart
        x = x ? x : 1U;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x >> 1;
}

#endif
