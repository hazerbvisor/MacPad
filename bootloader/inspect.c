#include "mp_bootloader.h"

#include <inttypes.h>
#include <stdio.h>

/* Do not include paths, arbitrary names, instruction words or image bytes. */
static const char *entry_profile(uint32_t status) {
    switch (status) {
    case MP_BL7_WRAPPER: return "wrapper-mismatch";
    case MP_BL7_FORMAT: return "format12-mismatch";
    case MP_BL7_HEADER: return "header-mismatch";
    case MP_BL7_COMMANDS: return "commands-mismatch";
    case MP_BL7_SECTIONS: return "sections-mismatch";
    case MP_BL7_METADATA_ONLY: return "metadata-only";
    default: return "unchecked";
    }
}

static void print_slice(unsigned i, const mp_bl_slice *s) {
    printf("dyld[%u] role=%" PRIu32 " raw-subtype=0x%08" PRIx32
           " platform=%" PRIu32 " minos=0x%" PRIx32 " sdk=0x%" PRIx32
           " flags=0x%" PRIx32 " blockers=0x%" PRIx32 " extra-commands=%" PRIu32,
           i, s->filetype, s->raw_subtype, s->platform, s->minos, s->sdk,
           s->flags, s->blockers, s->extra_commands);
    for (unsigned k = 0; k < s->extra_commands && k < MP_BL_AUX_LIMIT; k++)
        printf(" cmd=0x%" PRIx32, s->extra_ids[k]);
    if (s->raw_subtype == 0x80000002u)
        printf(" userland24-issues=0x%" PRIx32 " userland24-starts=%" PRIu32
               " entry7-profile=%s", s->arm64e_issues, s->arm64e_starts,
               entry_profile(s->entry7_status));
    if (s->has_uuid) {
        fputs(" uuid=", stdout);
        for (unsigned j = 0; j < 16; ++j) {
            if (j == 4 || j == 6 || j == 8 || j == 10) putchar('-');
            printf("%02x", (unsigned)s->uuid[j]);
        }
    }
    printf(" slice-size=%" PRIu64 " header-size=%" PRIu64, s->slice_size, s->header_size);
    if (s->has_entry) printf(" unslid-pc=0x%" PRIx64, s->pc);
    if (s->entry_in_text) printf(" entry-offset=0x%" PRIx64, s->entry_offset);
    else fputs(" entry-not-in-rx-text", stdout);
    printf(" segments=%" PRIu32 " fixups=%" PRIu32 " imports=%" PRIu32 "\n",
           s->segment_count, s->fixups_size, s->imports);
    for (unsigned j = 0; j < s->segment_count; j++) {
        const mp_bl_segment *a = mp_bootloader_segment(s, j);
        printf("dyld[%u] segment=%u vm=0x%" PRIx64 "+0x%" PRIx64
               " file=0x%" PRIx64 "+0x%" PRIx64 " access=%" PRIu32 "/%" PRIu32
               " flags=0x%" PRIx32 " sections=%" PRIu32,
               i, j, a->vmaddr, a->vmsize, a->fileoff, a->filesize, a->initprot,
               a->maxprot, a->flags, a->sections);
        if (a->page_size)
            printf(" chain-format=%u page-size=%u pages=%u",
                   (unsigned)a->pointer_format, (unsigned)a->page_size,
                   (unsigned)a->page_count);
        printf(" role=%u", (unsigned)a->role);
        for (unsigned k = 0; k < a->sections && k < MP_BL_AUX_LIMIT; k++)
            printf(" attr=0x%" PRIx32, a->attributes[k]);
        for (unsigned k = 0; k < a->page_count && k < MP_BL_AUX_LIMIT; k++)
            printf(" first=0x%x", (unsigned)a->page_start[k]);
        putchar('\n');
    }
}

int main(int argc, char **argv) {
    mp_bl_report report;
    if (argc != 2) {
        fputs("usage: inspect-loader INPUT\n", stderr);
        return 2;
    }
    if (!mp_bootloader_path(argv[1], &report)) {
        fputs("dyld status=not-admitted reason=unreadable-or-unsupported-metadata\n", stderr);
        return 1;
    }
    printf("dyld status=not-admitted slices=%" PRIu32 " metadata-bytes=%" PRIu32 "\n",
           report.count, report.bytes_read);
    for (unsigned i = 0; i < report.count; i++)
        print_slice(i, mp_bootloader_slice(&report, i));
    return ferror(stdout) ? 1 : 0;
}
