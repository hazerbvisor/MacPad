#ifndef MACPAD_CACHEMAP_TEST_FIXTURE_H
#define MACPAD_CACHEMAP_TEST_FIXTURE_H

#include "mp_cachemap.h"

/* Original test data only. Generate the input and trusted reference into
 * different buffers, each MP_CACHEMAP_FIXTURE_BYTES bytes. The descriptors
 * borrow those buffers. Use a 0, 16384 or 32768 byte slide. */
enum {
    MP_CACHEMAP_FIXTURE_FILES = 3, MP_CACHEMAP_FIXTURE_BYTES = 7 * 16384,
    MP_CACHEMAP_FIXTURE_BOOTSTRAP = 13 * 4, MP_CACHEMAP_FIXTURE_RESTART = 17 * 4
};
void mp_cachemap_fixture(uint8_t *bytes, mp_cachemeta_file *files);
/* Add an opt-in dynamic-data header and, when non-NULL, write a full
 * independent MP_CACHEMAP_CONFIG_BYTES reference for our synthetic page. */
void mp_cachemap_fixture_config(uint8_t *bytes, uint8_t *page);
mp_cachemap_pin mp_cachemap_fixture_pin(const mp_cachemeta_file *reference, uint64_t slide);
/* Copy probe.s fragments into the corresponding non-NULL destinations. */
void mp_cachemap_fixture_probe(uint8_t *bootstrap_out, uint8_t *restart_out);

#endif
