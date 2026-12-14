#ifndef MACPAD_MP_CACHEMAP_H
#define MACPAD_MP_CACHEMAP_H

#include "../cachemeta/mp_cachemeta.h"
#include "../darwinabi/mp_darwin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded original ARM64 fixtures only. This is not a host memory mapping. */
typedef struct mp_cachemap mp_cachemap;
enum { MP_CACHEMAP_CONFIG_BYTES = 16384 };
typedef enum {
    MP_CACHEMAP_OK, MP_CACHEMAP_ARGUMENT, MP_CACHEMAP_MEMBERS,
    MP_CACHEMAP_IDENTITY, MP_CACHEMAP_LAYOUT, MP_CACHEMAP_LOADER,
    MP_CACHEMAP_DEPENDENCY, MP_CACHEMAP_ALLOCATION
} mp_cachemap_status;

typedef struct {
    mp_cachemeta_target cache;
    mp_cachemeta_bootstrap bootstrap;
    /* Independently reserved, already slid guest interval, including holes. */
    uint64_t start, size;
    /* One required image, exact install name (without NUL) and identity. */
    const char *name;
    size_t name_size;
    uint8_t image_uuid[16];
    /* Complete trusted fixture bytes, never inferred from the input files. */
    const mp_cachemeta_file *reference;
    size_t count;
    /* Optional independent expected configuration page (NOT a member). */
    mp_cachemeta_file config_reference;
} mp_cachemap_pin;

typedef struct {
    uint64_t start, size, image_va; /* Slid region and dependency header. */
    mp_cachemeta_handoff loader;
    uint64_t config_va; /* Slid read-only page, zero when not configured. */
} mp_cachemap_info;

/* Pass a NULL-initialized handle, an independent trusted pin and stable,
 * disjoint arrays of test data. A successful snapshot owns all its bytes;
 * failure publishes nothing. One serialized owner per address space. The
 * caller must reserve [start, start+size) disjoint from all other mappings
 * before opening, and invalidate any translations when closing/remapping. */
mp_cachemap_status mp_cachemap_open(mp_cachemap **out, const mp_cachemeta_file *files,
                                    size_t count, const mp_cachemap_pin *pin);
/* As above, with one already copied-in packet and its unslid address.
 * Its entire content must equal the independent config_reference. It can
 * occupy only the page-sized hole declared by the pinned main header. */
mp_cachemap_status mp_cachemap_open_configured(mp_cachemap **out, const mp_cachemeta_file *files,
                                               size_t count, const mp_cachemap_pin *pin,
                                               uint64_t address, mp_cachemeta_file page);
void mp_cachemap_close(mp_cachemap **map);
int mp_cachemap_describe(const mp_cachemap *map, mp_cachemap_info *out);

/* mp_cpu_access callbacks. One nonempty span in one mapping; fetch
 * accepts one aligned word inside only the loader's checked __text. Never
 * overlap the buffer with map storage. Failure changes no destination. */
int mp_cachemap_read(void *map, uint64_t address, uint8_t *bytes, size_t size);
int mp_cachemap_write(void *map, uint64_t address, uint8_t *bytes, size_t size);
int mp_cachemap_fetch(void *map, uint64_t address, uint8_t *bytes, size_t size);

/* Positive shared_region_check_np for the task that owns this live map.
 * Dispatch once after an actual SVC; fetch the retired word through that
 * task's stable code map. Supply an all-or-nothing private guest copyout
 * outside the reservation. No empty-region or host fallback. */
mp_darwin_result mp_cachemap_query(const mp_cachemap *map, mp_cpu *cpu,
                                    mp_cpu_stop stop, mp_cpu_access fetch,
                                    mp_cpu_access copyout, void *context,
                                    mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
