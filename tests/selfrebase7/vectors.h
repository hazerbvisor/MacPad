#ifndef MACPAD_TEST_SELFREBASE7_VECTORS_H
#define MACPAD_TEST_SELFREBASE7_VECTORS_H

#include <stdint.h>

/* Public test values shared with the independent QEMU/TCG PACIA oracle.
 * target = base+0x1000; slots = base+{0x8000,0xc000}; diversity = 0x1234. */
static const struct {
    uint64_t base, ia[2];
} vectors[] = {
    { UINT64_C(0x140000000), { UINT64_C(0xf44e000140001000), UINT64_C(0xdf6f000140001000) } },
    { UINT64_C(0x440008000), { UINT64_C(0x235b000440009000), UINT64_C(0x2657000440009000) } }
};

#endif
