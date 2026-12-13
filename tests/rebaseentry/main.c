/* Test only the original self-rebasing fixture, not arbitrary images. */
#include "mp_cpu.h"
#include "mp_image.h"
#include "mp_chain_inventory.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_LIMIT (4u * 1024u * 1024u)
#define LIMIT 512u

typedef struct {
    mp_image image;
    mp_cpu cpu;
    uint64_t write_pc, write_addr;
    size_t write_size, writes;
} probe;

static int fetch(void *opaque, uint64_t addr, uint8_t *dst, size_t n) {
    return mp_image_fetch(&((probe *)opaque)->image, addr, dst, n);
}
static int read_guest(void *opaque, uint64_t addr, uint8_t *dst, size_t n) {
    return mp_image_read(&((probe *)opaque)->image, addr, dst, n);
}
static int write_guest(void *opaque, uint64_t addr, uint8_t *src, size_t n) {
    probe *p = opaque;
    if (!mp_image_write(&p->image, addr, src, n)) return 0;
    p->write_pc = p->cpu.pc;
    p->write_addr = addr;
    p->write_size = n;
    ++p->writes;
    return 1;
}
static uint64_t le64(const uint8_t bytes[8]) {
    uint64_t v = 0;
    for (unsigned int i = 0; i < 8; ++i) v |= (uint64_t)bytes[i] << (8 * i);
    return v;
}
static int run(const uint8_t *file, size_t n, uint64_t slide, int lock_first, uint64_t *store_witness) {
    probe p = {0};
    mp_image *im = &p.image;
    uint8_t before[8], after[8], code_before[4], code_after[4];
    uint8_t denied[] = {0x21, 0x43, 0x65, 0x87, 0x11, 0x22, 0x33, 0x44};
    static const uint8_t expected_marker[] = {42, 0, 0, 0, 0x44, 0x41, 0x54, 0x41};
    uint8_t marker[sizeof expected_marker];
    size_t slot_off = n;
    int ok = 0;
    if (!mp_image_open_bootstrap(im, file, n, slide)) goto end;
    mp_chain_inventory report;
    if (!mp_chain_inventory_read(im, &report) || report.count != 1 ||
        report.pointer_format != 2 || im->const_addr < im->base ||
        im->data_addr < im->base ||
        report.slots[0].slot_offset != im->const_addr - im->base ||
        report.slots[0].target_offset != im->data_addr - im->base)
        goto end;
    for (size_t i = 0; i < im->segment_count; ++i) {
        const mp_image_segment *s = &im->segments[i];
        if (strcmp(s->name, "__DATA_CONST") != 0 || im->const_addr < s->vmaddr) continue;
        const uint64_t delta = im->const_addr - s->vmaddr;
        if (s->fileoff <= n && delta <= n - s->fileoff && n - s->fileoff - delta >= 8)
            slot_off = (size_t)(s->fileoff + delta);
    }
    if (!slide || im->filetype != MP_IMAGE_DYLINKER ||
        im->data_size < sizeof marker || im->const_size < sizeof before ||
        slot_off == n || !im->chained.size ||
        !mp_image_read(im, im->const_addr, before, sizeof before) ||
        memcmp(before, file + slot_off, sizeof before) != 0 ||
        im->data_addr < slide || le64(before) != im->data_addr - slide ||
        !mp_image_read(im, im->data_addr, marker, sizeof marker) ||
        memcmp(marker, expected_marker, sizeof marker) != 0 ||
        !mp_image_fetch(im, im->entry, code_before, sizeof code_before) ||
        mp_image_fetch(im, im->const_addr, code_after, sizeof code_after) ||
        mp_image_fetch(im, im->data_addr, code_after, sizeof code_after) ||
        mp_image_write(im, im->entry, denied, sizeof code_before))
        goto end;

    if (lock_first) mp_image_seal(im);
    p.cpu.pc = im->entry;
    const mp_cpu_stop result = mp_cpu_run_mapped(&p.cpu, LIMIT, fetch, read_guest,
                                                  write_guest, &p);
    if (lock_first) {
        if (result != MP_CPU_FAULT || p.writes != 0 || p.cpu.pc != *store_witness ||
            p.cpu.pc < im->text_addr || p.cpu.pc - im->text_addr >= im->text_size ||
            !mp_image_read(im, im->const_addr, after, sizeof after) ||
            memcmp(before, after, sizeof before) != 0) goto end;
    } else {
        if (result != MP_CPU_EXIT || p.cpu.x[0] != 42 || p.writes != 1 ||
            p.write_size != 8 || p.write_addr != im->const_addr ||
            p.write_pc < im->text_addr || p.write_pc - im->text_addr >= im->text_size ||
            !mp_image_read(im, im->const_addr, after, sizeof after) ||
            le64(after) != im->data_addr) goto end;
        mp_image_seal(im);
        uint8_t sealed[8];
        if (mp_image_write(im, im->const_addr, denied, sizeof denied) ||
            !mp_image_read(im, im->const_addr, sealed, sizeof sealed) ||
            memcmp(after, sealed, sizeof sealed) != 0 ||
            !mp_image_read(im, im->data_addr, marker, sizeof marker) ||
            memcmp(marker, expected_marker, sizeof marker) != 0 ||
            !mp_image_write(im, im->data_addr, marker, sizeof marker)) goto end;
    }
    if (memcmp(before, file + slot_off, sizeof before) != 0 ||
        !mp_image_fetch(im, im->entry, code_after, sizeof code_after) ||
        memcmp(code_before, code_after, sizeof code_before) != 0) goto end;
    ok = 1;

end:
    if (ok && !lock_first) {
        *store_witness = p.write_pc;
        printf("original rebase: guest_base=0x%llx store_pc_offset=0x%llx slot=0x%llx target=0x%llx writes=%zu const=read-only\n",
               (unsigned long long)im->base,
               (unsigned long long)(p.write_pc - im->base),
               (unsigned long long)p.write_addr,
               (unsigned long long)im->data_addr, p.writes);
    }
    if (!ok)
        fprintf(stderr, "self-rebase failed: slide=0x%llx locked=%d pc=0x%llx writes=%zu\n",
                (unsigned long long)slide, lock_first,
                (unsigned long long)p.cpu.pc, p.writes);
    mp_image_close(im);
    return ok;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: test-rebase-entry <original self-rebase loader fixture>\n", stderr);
        return 2;
    }
    uint8_t *file = malloc(FILE_LIMIT + 1u);
    FILE *f = fopen(argv[1], "rb");
    if (!f || !file) {
        if (f) fclose(f);
        free(file);
        return 1;
    }
    const size_t n = fread(file, 1, FILE_LIMIT + 1u, f);
    const int loaded = !ferror(f) && feof(f) && n && n <= FILE_LIMIT;
    fclose(f);
    mp_image strict = {0};
    const int leaked_profile = loaded &&
        mp_image_open(&strict, file, n, UINT64_C(0x310000000));
    mp_image_close(&strict);
    if (leaked_profile) fputs("default mapper admitted the opt-in bootstrap fixture\n", stderr);
    uint64_t store_witness = 0;
    const int ok = loaded && !leaked_profile &&
        run(file, n, UINT64_C(0x310000000), 0, &store_witness) &&
        run(file, n, UINT64_C(0x430000000), 0, &store_witness) &&
        run(file, n, UINT64_C(0x430000000), 1, &store_witness);
    free(file);
    if (!ok) return 1;
    puts("PASS: original loader performed its own pointer fixup at two guest slides; const sealing blocked the same store");
    return 0;
}
