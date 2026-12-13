#ifndef MACPAD_MP_GUESTARGS_H
#define MACPAD_MP_GUESTARGS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MP_GUESTARGS_HEADER UINT64_C(0x100000000)
#define MP_GUESTARGS_DESCRIPTOR UINT64_C(0x300000000)
#define MP_GUESTARGS_ENTRY UINT64_C(0x300000100)
enum { MP_GUESTARGS_BUDGET = 64, MP_GUESTARGS_OK = 42, MP_GUESTARGS_BAD = 64 };

/* Copy the original probe's little-endian guest instructions as ordinary
 * data. NULL measures; a short buffer returns zero without writes. */
size_t mp_guestargs_text(uint8_t *dst, size_t capacity);

/* Same frame checks, then call a constructor and tail-branch to the app.
 * Host must supply a read-only descriptor of four little-endian u64 values:
 * 1, executable header, validated constructor PC, validated app entry PC.
 * Validate each entry belongs to the correct sealed guest text range. */
size_t mp_guestargs_handoff_text(uint8_t *dst, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
