#ifndef MP_IA_TEST_H
#define MP_IA_TEST_H

#include "gate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); \
} } while (0)

static const MPGuestAuth test_key = {
    UINT64_C(0x0123456789abcdef), UINT64_C(0x0fedcba987654321)
};

static uint64_t read64(const uint8_t *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

#endif
