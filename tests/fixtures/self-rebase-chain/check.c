/* Exercise only the two original, SDK-free chain fixtures. */
#include "mp_cpu.h"
#include "mp_chain_inventory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CAP = 4 * 1024 * 1024, LIMIT = 512 };
typedef enum { VALID, INVALID, SEALED } mode;
typedef struct {
    size_t slot[2], width, constant, data, chain, starts, record;
} layout;
typedef struct {
    mp_image im;
    mp_cpu cpu;
    mp_chain_inventory report;
    uint64_t slot[2], store_pc;
    unsigned table_seen, slot_reads[2], marker_reads[2], attempts, stores;
} run;

static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put64(uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (8*i));
}

static int fetch(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    return mp_image_fetch(&((run *)ctx)->im, a, b, n);
}
static int read_guest(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    run *r = ctx;
    if (!mp_image_read(&r->im, a, b, n)) return 0;
    if (a == r->im.base + r->im.chained.offset + r->im.chained.size - 2 && n == 2)
        ++r->table_seen; /* page_start, last field of this generated table */
    for (unsigned i = 0; i < 2; ++i) {
        if (a == r->slot[i] && n == 8) ++r->slot_reads[i];
        if (a == r->im.data_addr + 8*i && n == 4) ++r->marker_reads[i];
    }
    return 1;
}
static int write_guest(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    run *r = ctx;
    ++r->attempts;
    if (!r->stores) r->store_pc = r->cpu.pc;
    if (r->stores >= 2 || r->report.count != 2 || a != r->slot[r->stores] || n != 8 ||
        a != r->im.base + r->report.slots[r->stores].slot_offset ||
        r->table_seen != 1 || r->slot_reads[0] != 1 || r->slot_reads[1] != 1 ||
        r->marker_reads[0] != 1 || r->marker_reads[1] != 1) return 0;
    uint8_t expected[8];
    const uint64_t target = r->im.base + r->report.slots[r->stores].target_offset;
    if (target != r->im.data_addr + 8*r->stores) return 0;
    put64(expected, target);
    if (memcmp(expected, b, 8) || !mp_image_write(&r->im, a, b, n)) return 0;
    ++r->stores;
    return 1;
}

static int execute(const uint8_t *file, size_t n, const layout *l, uint64_t slide,
                   mode which, uint64_t *witness) {
    run r = {0};
    if (!mp_image_open_bootstrap(&r.im, file, n, slide)) return 0;
    for (unsigned i = 0; i < 2; ++i) r.slot[i] = r.im.const_addr + l->slot[i];
    /* Never let an inventory failure stand in for the guest rejecting a bad
     * image. Positive runs independently verify both write addresses/values. */
    if (which != INVALID && (!mp_chain_inventory_read(&r.im, &r.report) ||
        r.report.count != 2 || r.report.pointer_format != 2)) {
        mp_image_close(&r.im);
        return 0;
    }
    if (which == SEALED) mp_image_seal(&r.im);
    r.cpu.pc = r.im.entry;
    r.cpu.sp = UINT64_C(0x700002000);
    for (unsigned i = 0; i < 30; ++i) r.cpu.x[i] = UINT64_MAX;
    const mp_cpu_stop stop = mp_cpu_run_mapped(&r.cpu, LIMIT, fetch, read_guest, write_guest, &r);
    uint8_t expected[56], actual[56];
    memcpy(expected, file + l->constant, l->width);
    int ok;
    if (which == VALID) {
        ok = stop == MP_CPU_EXIT && r.cpu.x[0] == 42 && r.stores == 2 && r.attempts == 2 &&
             r.slot_reads[0] == 2 && r.slot_reads[1] == 2 &&
             r.marker_reads[0] == 2 && r.marker_reads[1] == 2;
        for (unsigned i = 0; i < 2; ++i) put64(expected+l->slot[i], r.im.data_addr+8*i);
        *witness = r.store_pc;
        mp_image_seal(&r.im);
        for (unsigned i = 0; i < 2; ++i)
            if (mp_image_write(&r.im, r.slot[i], expected, 8)) ok = 0;
    } else if (which == SEALED) {
        ok = stop == MP_CPU_FAULT && r.cpu.pc == *witness && r.attempts == 1 && !r.stores;
    } else {
        ok = stop == MP_CPU_EXIT && r.cpu.x[0] == 64 && !r.attempts;
    }
    ok = ok && r.cpu.sp == UINT64_C(0x700002000) &&
         mp_image_read(&r.im, r.im.const_addr, actual, l->width) &&
         !memcmp(expected, actual, l->width) &&
         mp_image_read(&r.im, r.im.data_addr, actual, 16) && !memcmp(actual, file+l->data, 16);
    if (!ok)
        fprintf(stderr, "chain proof: mode=%d stop=%d guest pc offset=%llx stores=%u/%u\n",
                (int)which, (int)stop, (unsigned long long)(r.cpu.pc-r.im.base),
                r.stores, r.attempts);
    mp_image_close(&r.im);
    return ok;
}

/* Locate only the fields for mutation. Slots and marker bounds are taken
 * independently from the source layout, not decoded from guest results. */
static int inspect(const uint8_t *file, size_t n, layout *l) {
    mp_image im = {0};
    if (!mp_image_open_bootstrap(&im, file, n, 0)) return 0;
    const int shape = im.base == 0 && im.segment_count == 4 &&
        im.const_size == l->width && im.data_size == 16 &&
        im.const_addr == im.segments[1].fileoff && im.data_addr == im.segments[2].fileoff &&
        im.segments[3].vmaddr == im.segments[3].fileoff &&
        im.chained.size == 80;
    l->constant = (size_t)im.const_addr;
    l->data = (size_t)im.data_addr;
    l->chain = im.chained.offset;
    const size_t length = im.chained.size;
    mp_image_close(&im);
    if (!shape) return 0;
    const uint32_t starts = u32(file+l->chain+4);
    if (starts != 32) return 0;
    l->starts = l->chain+starts;
    const uint32_t rel = u32(file+l->starts+8);
    if (rel != length-starts-24) return 0;
    l->record = l->starts+rel;
    return 1;
}

static int check(uint8_t *file, size_t n, int spaced) {
    layout l = spaced ? (layout){.slot={16,40}, .width=56} : (layout){.slot={8,24}, .width=40};
    if (!inspect(file, n, &l)) return 0;
    const uint64_t slide = UINT64_C(0x431238000);
    uint64_t pc = 0;
    if (!execute(file,n,&l,UINT64_C(0x310000000),VALID,&pc) ||
        !execute(file,n,&l,slide,VALID,&pc) || !execute(file,n,&l,slide,SEALED,&pc) ||
        !execute(file,n,&l,0,INVALID,&pc)) return 0;

    /* Change one bit per fresh map, including both padding gaps.
     * A malformed second entry must not patch the first. */
    const size_t fields[][2] = {
        {l.chain,32}, {l.starts,24}, {l.record,24}, {l.constant+l.slot[0],8},
        {l.constant+l.slot[1],8}, {l.data,4}, {l.data+8,4}
    };
    unsigned mutations = 0;
    for (size_t i=0; i<sizeof fields/sizeof fields[0]; ++i) {
        for (size_t b=0; b<8*fields[i][1]; ++b) {
            uint8_t *byte = file + fields[i][0]+b/8;
            *byte ^= (uint8_t)(1u << (b%8));
            const int ok = execute(file,n,&l,slide,INVALID,&pc);
            *byte ^= (uint8_t)(1u << (b%8));
            if (!ok) {
                fprintf(stderr,"unexpected acceptance: field=%zu bit=%zu\n",i,b);
                return 0;
            }
            ++mutations;
        }
    }

    /* Strong control: change only data/metadata in our own scratch copy,
     * not one instruction. Move the first slot and pick a different stride. */
    memset(file+l.constant, 0xa5, l.width);
    l.slot[0] = 0;
    l.slot[1] = l.width-8;
    file[l.record+22] = file[l.record+23] = 0;
    put64(file+l.constant, (uint64_t)l.data | ((uint64_t)(l.slot[1]/4) << 51));
    put64(file+l.constant+l.slot[1], (uint64_t)l.data+8);
    if (!execute(file,n,&l,slide,VALID,&pc)) return 0;
    printf("PASS: %s guest decoded two pointers, followed moved slots under unchanged text and rejected %u bit mutations before a store\n",
           spaced ? "spaced" : "compact", mutations);
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    for (int i=1; i<=2; ++i) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) return 1;
        uint8_t *file = malloc(CAP+1u);
        const size_t n = file ? fread(file,1,CAP+1u,f) : 0;
        const int ok = !ferror(f) && feof(f) && n && n<=CAP && check(file,n,i==2);
        fclose(f);
        free(file);
        if (!ok) return 1;
    }
    return 0;
}
