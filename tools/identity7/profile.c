/* The caller supplies the already-opened standalone regular file on FD 0.
 * Only fixed numeric fields and a UUID can be returned. No instruction,
 * chained pointer or signature data is fetched by this helper. */
#include "../../bootloader/mp_bootloader.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    mp_bl_report report;
    if (!mp_bootloader_fd(0, &report) || report.count != 1) return 1;
    const mp_bl_slice *s = &report.slices[0];
    static const uint8_t zero[16] = {0};
    if (s->arm64e_issues || s->arm64e_starts != 5 || s->segment_count != 7 ||
        s->raw_subtype != 0x80000002u || s->filetype != 7 || s->platform != 1 ||
        !s->entry_in_text || !s->has_uuid || !memcmp(s->uuid, zero, 16) ||
        s->slice_size < 4 || s->entry_offset > s->slice_size - 4) return 1;
    printf("{\"cpu\":\"0x0100000c\",\"raw_subtype\":\"0x%08" PRIx32 "\","
           "\"platform\":%" PRIu32 ",\"filetype\":%" PRIu32 ","
           "\"slice_offset\":%" PRIu64 ",\"slice_size\":%" PRIu64 ","
           "\"entry_offset\":%" PRIu64 ",\"uuid\":\"",
           s->raw_subtype, s->platform, s->filetype, s->slice_offset, s->slice_size,
           s->entry_offset);
    for (unsigned i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) putchar('-');
        printf("%02x", (unsigned)s->uuid[i]);
    }
    puts("\"}");
    return fflush(stdout) || ferror(stdout);
}
