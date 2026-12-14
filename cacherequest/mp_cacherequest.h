#ifndef MACPAD_MP_CACHEREQUEST_H
#define MACPAD_MP_CACHEREQUEST_H

#include "../bootsvc/mp_bootsvc.h"
#include "../cachemap/mp_cachemap.h"
#include "../darwinfiles/mp_darwinfiles.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Original plain ARM64 test fixtures only. Present one actual loader SVC
 * after an empty-region result, with the task's live virtual file table.
 * The caller supplies owner, an independent immutable pin, a NULL handle,
 * and an already disjoint guest reservation. Read is an all-or-nothing
 * copy-in from the task's private data, never a host address conversion.
 * All objects and input buffers must be disjoint and stable throughout.
 * A nonempty pin->config_reference explicitly requires one additional
 * final {-1,1,0} file entry for a private, page-aligned guest copy-in.
 * This cannot replace a file or authorize any executable bytes.
 * Success revokes the empty-region service, then publishes a private
 * snapshot that survives guest descriptor close.
 * On any rejection no map, guest memory or descriptor state is published.
 * The caller is responsible for closing the map on teardown. */
mp_darwin_result mp_cacherequest_handle(mp_cachemap **map, const mp_cachemap_pin *pin,
                                         mp_bootsvc_t *services, const mp_darwinfiles *table,
                                         uint32_t owner, mp_cpu *cpu, mp_cpu_stop stop,
                                         mp_cpu_access fetch, mp_cpu_access read, void *context,
                                         mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
