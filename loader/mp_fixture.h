#ifndef MACPAD_MP_FIXTURE_H
#define MACPAD_MP_FIXTURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MP_FIXTURE_CAPACITY 32768u
#define MP_FIXTURE_TEXT_BASE UINT64_C(0x100000000)
#define MP_FIXTURE_ENTRY     UINT64_C(0x100000200)
#define MP_FIXTURE_DATA      UINT64_C(0x100004000)

/* Emit a synthetic, unsigned Mach-O metadata fixture. Words are host-endian.
 * Output must not overlap either input. Pass NULL data only for size zero.
 * Returns bytes written, or zero on invalid arguments/insufficient capacity. */
size_t mp_fixture_build(uint8_t *dst, size_t capacity,
                        const uint32_t *words, size_t word_count,
                        const uint8_t *data, size_t data_size);

#ifdef __cplusplus
}
#endif
#endif
