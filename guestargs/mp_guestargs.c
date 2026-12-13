#include "mp_guestargs.h"

/* Assembled from probe.s. Verify byte-for-byte with sh guestargs/test.sh --assemble. */
static const uint32_t prefix[] = {
    0xf94003e9u, 0xd2c0002au, 0xcb0a012bu, 0xb500046bu,
    0xb940012bu, 0x529f59eau, 0x72bfddaau, 0x4b0a016bu,
    0x350003cbu, 0xf94007e9u, 0xd1000929u, 0xb5000369u,
    0xa9412be9u, 0x9100e3ebu, 0xcb0b012bu, 0xb50002ebu,
    0x910107ebu, 0xcb0b014bu, 0xb500028bu, 0xa94233ebu,
    0xb500024bu, 0xb500022cu, 0xf9401bebu, 0xb50001ebu,
    0xf940012bu, 0xd28e0dacu, 0xf2ae05acu, 0xf2cdee4cu,
    0xf2ecac4cu, 0xcb0c016bu, 0xb500010bu, 0x3940212bu,
    0x350000cbu, 0x7940014bu, 0x5100dd6bu, 0x3500006bu,
};
static const uint32_t standalone[] = {
    0x52800540u, 0xd65f03c0u, 0x52800800u, 0xd65f03c0u,
};
static const uint32_t handoff[] = {
    0x14000004u, 0xd503201fu, 0x52800800u, 0xd65f03c0u,
    0xd2c0006eu, 0xa94031cbu, 0xd100056bu, 0xb5ffff6bu,
    0xf94003e9u, 0xcb09018cu, 0xb5ffff0cu, 0xa94139cdu,
    0xb4fffecdu, 0xb4fffeaeu, 0xa9bf7beeu, 0xd63f01a0u,
    0xa8c17beeu, 0xf94007e0u, 0x910043e1u, 0x9100a3e2u,
    0x9100c3e3u, 0xd61f01c0u,
};
_Static_assert(sizeof prefix + sizeof handoff <= 4 * MP_GUESTARGS_BUDGET,
               "probe exceeds bounded budget");

static size_t copy_text(uint8_t *dst, size_t capacity, const uint32_t *tail, size_t tail_bytes) {
    const size_t length = sizeof prefix + tail_bytes;
    if (!dst) return length;
    if (capacity < length) return 0;
    for (size_t i = 0; i < length; i += 4) {
        uint32_t w = i < sizeof prefix ? prefix[i / 4] : tail[(i - sizeof prefix) / 4];
        for (unsigned j = 0; j < 4; ++j) dst[i + j] = (uint8_t)(w >> (8 * j));
    }
    return length;
}

size_t mp_guestargs_text(uint8_t *dst, size_t capacity) {
    return copy_text(dst, capacity, standalone, sizeof standalone);
}

size_t mp_guestargs_handoff_text(uint8_t *dst, size_t capacity) {
    return copy_text(dst, capacity, handoff, sizeof handoff);
}
