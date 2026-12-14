#ifndef MP_DARWINFILES_H
#define MP_DARWINFILES_H

#include "../darwinabi/mp_darwin.h"
#include "../guestfs/mp_guestfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* One owner, one flat, explicitly registered read-only guest directory.
 * Caller retains the immutable names and bytes, no aliases or concurrent
 * access. Private host bookkeeping: never expose to guest memory. */
enum { MP_DARWINFILES_PAGE = 16384 };
typedef struct {
    mp_guestfs_t fs;
    uint32_t owner;
} mp_darwinfiles;

int mp_darwinfiles_init(mp_darwinfiles *table, uint32_t owner, const char *directory,
                        const mp_guestfs_file_t *files, size_t count);
void mp_darwinfiles_clear(mp_darwinfiles *table);

/* Borrow a registered regular file for another virtual service in the same
 * serialized task. The host supplies owner. Never return this descriptor to
 * the guest. It is valid only while the handle, table and inputs remain live.
 * On failure out is unchanged. */
int mp_darwinfiles_view(const mp_darwinfiles *table, uint32_t owner, uint64_t fd,
                        mp_guestfs_file_t *out);

/* Pass the actual SVC stop and callbacks for its serialized task exactly
 * once. copyout must commit the entire span or nothing. No guest pointer
 * is a host pointer; file names are never sent to the host filesystem.
 * A valid unsupported request changes only the decoded trap. Guest errno
 * and success change X0, X1 and carry, never the already advanced PC. */
mp_darwin_result mp_darwinfiles_handle(mp_darwinfiles *table, mp_cpu *cpu,
                                       mp_cpu_stop stop, mp_cpu_access fetch,
                                       mp_cpu_access read, mp_cpu_access copyout,
                                       void *context, mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
