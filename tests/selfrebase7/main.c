/* Isolated interpreter witness for the source-built self-rebase7 fixture.
 * No public mapper, native code page, process, file or host key is exposed. */
#include "bootloader/mp_bootloader.h"
#include "cpu/mp_cpu.h"
#include "darwinabi/mp_darwin.h"
#include "guestauth/mp_guest_auth.h"
#include "image/mp_image.h"
#include "fixture.h"
#include "vectors.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "selfrebase7:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)

enum { PAGE = 0x4000, FIXUPS = 7 * PAGE, SLOTS = 5, BUDGET = 2048,
       PAC1 = PAC0 + 20, STORE = PAC1 + 8, RW = MP_IMAGE_R | MP_IMAGE_W,
       CALL = ENTRY != TEXT, BRAA = END - 12, RELOAD = BRAA - 12,
       DENY_STORE = SVC != 0 && !CALL };
static const MPGuestAuth guest = {
    UINT64_C(0x0123456789abcdef), UINT64_C(0x0fedcba987654321)
};
static uint8_t memory[sizeof original]; /* private guest copy, reset for each case */

typedef struct {
    mp_cpu cpu;
    uint64_t base, store_pc[SLOTS];
    unsigned vector, fetches, retired, reads, raw, readback, pacs, attempts, writes;
    uint64_t seal_pc, denied_pc;
    unsigned const_access, const_ceiling;
    uint64_t reload_pc, branch_pc, target_read_pc;
    unsigned target_fetches;
} probe;

static uint64_t word(const uint8_t *p, unsigned n) {
    uint64_t x = 0;
    for (unsigned i = 0; i < n; ++i) x |= (uint64_t)p[i] << (8 * i);
    return x;
}

static int metadata(void *ctx, uint64_t offset, void *dst, size_t n) {
    (void)ctx;
    if (offset > sizeof original || n > sizeof original - offset) return 0;
    memcpy(dst, original + offset, n);
    return 1;
}

static void census(void) {
    mp_bl_report report;
    mp_bl_chain_counts counts;
    CHECK(mp_bootloader_profile(metadata, NULL, sizeof original, &report));
    const mp_bl_slice *s = &report.slices[0];
    CHECK(report.count == 1 && !s->slice_offset && !s->base && s->header_size <= TEXT);
    CHECK(s->entry_in_text && s->pc == ENTRY && s->entry_offset == ENTRY);
    CHECK(s->segment_count == 7 && !s->arm64e_issues && s->arm64e_starts == SLOTS);
    CHECK(s->segments[1].role == MP_BL_CONST && s->segments[1].flags == 16 &&
          s->segments[1].vmaddr == PAGE && s->segments[1].initprot == RW &&
          s->segments[1].maxprot == RW);
    CHECK(s->fixups_offset == FIXUPS && s->fixups_size == 176 && !s->imports);
    CHECK((s->blockers & (MP_BL_UNPINNED | MP_BL_ARM64E)) == (MP_BL_UNPINNED | MP_BL_ARM64E));
    for (unsigned i = 0; i < 7; ++i) {
        const mp_bl_segment *m = &s->segments[i];
        CHECK(m->vmsize == (i == 2 ? 2 : 1) * PAGE);
        for (unsigned j = 0; j < m->page_count; ++j)
            CHECK(m->pointer_format == 12 && m->page_size == PAGE && !m->page_start[j]);
    }
    CHECK(mp_bootloader_count_arm64e(original, sizeof original, &counts));
    CHECK(counts.pages == SLOTS && counts.plain == 3 && counts.authenticated == 2 && !counts.tagged);
    for (unsigned i = 1; i <= SLOTS; ++i) {
        uint64_t raw = (i == 2 || i == 3) ? UINT64_C(0x8001123400001000) : TEXT;
        CHECK(word(original + i * PAGE, 8) == raw);
    }
    mp_image im;
    CHECK(!mp_image_open(&im, original, sizeof original, vectors[0].base));
    CHECK(!mp_image_open_bootstrap(&im, original, sizeof original, vectors[0].base));
}

static probe start(unsigned i) {
    const uint64_t base = vectors[i].base;
    probe p = {.base = base, .vector = i, .const_access = RW, .const_ceiling = RW,
               .cpu = {.pc = base + ENTRY, .sp = 0x7fff8010}};
    /* Poison scratch registers; RET to zero is the CPU's synthetic stop. */
    for (unsigned j = 0; j < 30; ++j) p.cpu.x[j] = UINT64_C(0xdead000000000000) + j;
    memcpy(memory, original, sizeof memory);
    return p;
}

static int code(void *ctx, uint64_t pc, uint8_t *out, size_t n) {
    probe *p = ctx;
    const uint64_t off = pc - p->base;
    if (n != 4 || off < TEXT || off > END - 4 || off % 4) return 0;
    memcpy(out, memory + off, n);
    return 1;
}

static int fetch(void *ctx, uint64_t pc, uint8_t *out, size_t n) {
    probe *p = ctx;
    const uint64_t off = pc - p->base;
    if (CALL && off < ENTRY && (p->branch_pc != BRAA || off != TEXT + 4 * p->target_fetches))
        return 0;
    if (!code(ctx, pc, out, n)) return 0;
    if (off < ENTRY) ++p->target_fetches;
    ++p->fetches;
    return 1;
}

static int load(void *ctx, uint64_t addr, uint8_t *out, size_t n) {
    probe *p = ctx;
    const uint64_t off = addr - p->base;
    if (!n || n > 16 || off > sizeof memory - n) return 0;
    if (off > TEXT - n && !(off >= FIXUPS && off <= FIXUPS + 176 - n)) {
        /* Exactly one load of each original, then one of each result. */
        if (n != 8 || (p->writes && p->writes != SLOTS) ||
            (off == PAGE && !(p->const_access & MP_IMAGE_R))) return 0;
        unsigned *seen = p->writes ? &p->readback : &p->raw;
        if (*seen < SLOTS) {
            if (off != (*seen + 1) * PAGE) return 0;
            ++*seen;
        } else {
            /* Only call7 may reload a signed pointer after readback, and
             * its callee must then load the sealed plain pointer. */
            const uint64_t pc = p->cpu.pc - p->base;
            if (!CALL || p->seal_pc != SVC || p->readback != SLOTS) return 0;
            if (pc == RELOAD && off == 2 * PAGE && !p->reload_pc &&
                word(memory + pc, 4) == 0xf9400290u && p->cpu.x[20] == addr)
                p->reload_pc = pc;
            else if (pc == TEXT && off == PAGE && p->branch_pc == BRAA &&
                     !p->target_read_pc && word(memory + pc, 4) == 0xf9400260u &&
                     p->cpu.x[19] == addr) p->target_read_pc = pc;
            else return 0;
        }
    }
    memcpy(out, memory + off, n);
    ++p->reads;
    return 1;
}

static uint64_t expected(const probe *p, unsigned i) {
    return i == 1 || i == 2 ? vectors[p->vector].ia[i - 1] : p->base + TEXT;
}

static int store(void *ctx, uint64_t addr, uint8_t *src, size_t n) {
    probe *p = ctx;
    const unsigned i = p->writes;
    const uint64_t pc = p->cpu.pc - p->base;
    ++p->attempts;
    if (addr == p->base + PAGE && n == 8 &&
        !(p->const_access & p->const_ceiling & MP_IMAGE_W)) {
        /* Establish a protection denial, not merely an out-of-order write. */
        if (DENY_STORE && p->seal_pc && pc == END - 12 && word(memory + pc, 4) == 0xf900027fu &&
            p->cpu.x[19] == addr && !word(src, 8)) p->denied_pc = pc;
        return 0;
    }
    /* Match the actual STR X24+i,[X19+i] and its PC and register values.
     * Only the interpreter-supplied bytes can become the new slot value. */
    if (i >= SLOTS || n != 8 || p->raw != SLOTS || p->pacs != 2 ||
        pc != STORE + 4 * i || word(memory + pc, 4) != 0xf9000278u + 33 * i ||
        addr != p->base + (i + 1) * PAGE || p->cpu.x[19 + i] != addr ||
        p->cpu.x[24 + i] != word(src, 8) || word(src, 8) != expected(p, i))
        return 0;
    memcpy(memory + (addr - p->base), src, n);
    p->store_pc[p->writes++] = pc;
    return 1;
}

/* Restricted test-only semantics for exactly two PACIA X16,X17 sites,
 * after the unmodified CPU refused the instruction without advancing. */
static int pacia(probe *p, const MPGuestAuth *key) {
    const uint64_t pc = p->cpu.pc - p->base;
    const uint64_t slot = p->base + (2 + p->pacs) * PAGE;
    const uint64_t target = p->base + TEXT;
    uint64_t result;
    if (p->pacs >= 2 || p->raw != SLOTS || p->attempts ||
        pc != (p->pacs ? PAC1 : PAC0) || word(memory + pc, 4) != 0xdac10230u ||
        p->cpu.x[16] != target || p->cpu.x[17] != ((UINT64_C(0x1234) << 48) | slot) ||
        !mp_guest_auth_sign(key, target, slot, 0x1234, 0, 1, &result) ||
        result != vectors[p->vector].ia[p->pacs]) return 0;
    p->cpu.x[16] = result;
    p->cpu.pc += 4;
    ++p->pacs;
    return 1;
}

/* A terminal RET is reported separately; faults and unsupported operations
 * never contribute to the retired count. Each PACIA consumes one step. */
static mp_cpu_stop run(probe *p, const MPGuestAuth *key, unsigned budget) {
    for (unsigned i = 0; i < budget; ++i) {
        const uint64_t pc = p->cpu.pc;
        const unsigned before = p->fetches;
        mp_cpu_stop stop = mp_cpu_run_mapped(&p->cpu, 1, fetch, load, store, p);
        CHECK(p->fetches == before + 1 && p->cpu.sp == 0x7fff8010 && !p->cpu.x[30]);
        if (stop == MP_CPU_UNSUPPORTED) {
            CHECK(p->cpu.pc == pc);
            if (!pacia(p, key)) return stop;
        } else if (stop == MP_CPU_SVC) {
            CHECK(p->cpu.pc == pc + 4);
            ++p->retired;
            return stop;
        } else if (stop != MP_CPU_LIMIT) {
            CHECK(p->cpu.pc == pc);
            return stop;
        }
        ++p->retired;
    }
    return MP_CPU_LIMIT;
}

/* Same guest ABI and one-way __DATA_CONST policy as guestprotect.
 * Its production inventory is format-2 only; keep this witness test-local.
 * No syscall is forwarded, and no host memory permission changes. */
static int protect(probe *p, mp_cpu_stop stop) {
    mp_darwin_trap t;
    mp_cpu *c = &p->cpu;
    if (!SVC || p->seal_pc || p->const_access != RW || p->const_ceiling != RW ||
        p->writes != SLOTS || p->attempts != SLOTS || p->pacs != 2 ||
        !mp_darwin_decode(c, stop, code, p, &t) || t.pc != p->base + SVC ||
        t.kind != MP_DARWIN_BSD || t.raw_x16 != 74 || c->x[0] != p->base + PAGE ||
        c->x[1] != PAGE || c->x[2] != MP_IMAGE_R) return 0;
    for (unsigned i = 0; i < SLOTS; ++i)
        if (p->store_pc[i] != STORE + i * 4 ||
            word(memory + (i + 1) * PAGE, 8) != expected(p, i)) return 0;
    p->seal_pc = t.pc - p->base;
    p->const_access = p->const_ceiling = MP_IMAGE_R;
    c->x[0] = c->x[1] = 0;
    c->nzcv &= ~UINT32_C(0x20000000);
    return 1;
}

static void refuse(probe bad, mp_cpu_stop stop) {
    const mp_cpu before = bad.cpu;
    CHECK(!protect(&bad, stop));
    CHECK(!bad.seal_pc && bad.const_access == RW && bad.const_ceiling == RW &&
          bad.cpu.pc == before.pc && bad.cpu.nzcv == before.nzcv &&
          !memcmp(bad.cpu.x, before.x, sizeof before.x));
}

static void request(probe *p, mp_cpu_stop stop) {
    const uint32_t carry = UINT32_C(0x20000000);
    CHECK(stop == MP_CPU_SVC && p->cpu.pc == p->base + SVC + 4 &&
          (p->cpu.nzcv & carry) && !p->readback && p->fetches == p->retired);
    /* Shadow records never resume. Even high selector aliases, an absent
     * fifth store or a correct request attributed to a different PC fail. */
    refuse(*p, MP_CPU_LIMIT);
    probe bad = *p;
    bad.cpu.pc -= 4;
    refuse(bad, stop);
    for (unsigned i = 0; i < SLOTS; ++i) {
        bad = *p;
        bad.store_pc[i] = 0;
        refuse(bad, stop);
    }
    const unsigned regs[] = {0, 1, 2, 16};
    for (unsigned r = 0; r < 4; ++r) {
        for (unsigned bit = 0; bit < 64; ++bit) {
            bad = *p;
            bad.cpu.x[regs[r]] ^= UINT64_C(1) << bit;
            refuse(bad, stop);
        }
    }
    const mp_cpu before = p->cpu;
    CHECK(protect(p, stop) && p->seal_pc == SVC);
    CHECK(p->const_access == MP_IMAGE_R && p->const_ceiling == MP_IMAGE_R);
    CHECK(!p->cpu.x[0] && !p->cpu.x[1] && p->cpu.pc == before.pc &&
          p->cpu.nzcv == (before.nzcv & ~carry));
    bad = *p;
    bad.cpu = before;
    CHECK(!protect(&bad, stop)); /* No second request on the same record. */
}

/* A single supervised BRAA X16,X17 after the stock decoder refused it.
 * Authenticate against the independent expected target, never use a
 * stripped register value or a host address to choose the next PC. */
static int branch(probe *p, const MPGuestAuth *key) {
    const uint64_t slot = p->base + 2 * PAGE, target = p->base + TEXT;
    if (!CALL || p->branch_pc || p->target_fetches || p->cpu.pc != p->base + BRAA ||
        word(memory + BRAA, 4) != 0xd71f0a11u || p->reload_pc != RELOAD ||
        p->readback != SLOTS || p->store_pc[1] != STORE + 4 || p->seal_pc != SVC ||
        p->const_access != MP_IMAGE_R || p->const_ceiling != MP_IMAGE_R ||
        p->cpu.x[17] != ((UINT64_C(0x1234) << 48) | slot) ||
        p->cpu.x[16] != word(memory + 2 * PAGE, 8) ||
        !mp_guest_auth_verify(key, p->cpu.x[16], target, slot, 0x1234, 0, 1))
        return 0;
    p->cpu.pc = target;
    p->branch_pc = BRAA;
    ++p->retired;
    return 1;
}

static void deny_branch(probe p, const MPGuestAuth *key) {
    const uint64_t before = p.cpu.pc;
    CHECK(!branch(&p, key) && p.cpu.pc == before && !p.target_fetches && !p.branch_pc);
    uint8_t out[4];
    CHECK(!fetch(&p, p.base + TEXT, out, 4) && !p.target_fetches);
}

static void transfer(probe *p, mp_cpu_stop stop) {
    CHECK(stop == MP_CPU_UNSUPPORTED && p->cpu.pc == p->base + BRAA &&
          p->fetches == p->retired + 1 && p->reload_pc == RELOAD);
    CHECK(p->cpu.x[16] == expected(p, 1) && !p->target_fetches);
    deny_branch(*p, NULL);
    deny_branch(*p, &(MPGuestAuth){guest.key_lo, guest.key_hi});
    probe bad = *p;
    bad.seal_pc = 0;
    deny_branch(bad, &guest);
    bad = *p;
    bad.cpu.pc -= 4;
    deny_branch(bad, &guest);
    bad = *p;
    bad.reload_pc = 0;
    deny_branch(bad, &guest);
    for (unsigned r = 16; r <= 17; ++r) {
        for (unsigned bit = 0; bit < 64; ++bit) {
            bad = *p;
            bad.cpu.x[r] ^= UINT64_C(1) << bit;
            deny_branch(bad, &guest);
        }
    }
    CHECK(branch(p, &guest) && p->cpu.pc == p->base + TEXT && !p->target_fetches);
}

static void modified_slot(unsigned slide) {
    /* Inject damage on separate runs immediately before the actual
     * LDR. X16 must contain the changed word, and BRAA must refuse it. */
    for (unsigned bit = 0; bit < 64; ++bit) {
        probe p = start(slide);
        mp_cpu_stop stop = run(&p, &guest, BUDGET);
        CHECK(stop == MP_CPU_SVC && protect(&p, stop));
        const unsigned steps = (RELOAD - SVC - 4) / 4;
        CHECK(run(&p, &guest, steps) == MP_CPU_LIMIT && p.cpu.pc == p.base + RELOAD);
        memory[2 * PAGE + bit / 8] ^= (uint8_t)(1u << (bit % 8));
        CHECK(run(&p, &guest, BUDGET - p.retired) == MP_CPU_UNSUPPORTED &&
              p.cpu.pc == p.base + BRAA && p.reload_pc == RELOAD);
        CHECK(p.cpu.x[16] == (expected(&p, 1) ^ (UINT64_C(1) << bit)));
        deny_branch(p, &guest);
    }
}

static void success(unsigned slide) {
    probe p = start(slide);
    mp_cpu_stop stop = run(&p, &guest, BUDGET);
    if (SVC) {
        request(&p, stop);
        stop = run(&p, &guest, BUDGET - p.retired);
        CHECK(p.const_access == MP_IMAGE_R);
        if (CALL) {
            transfer(&p, stop);
            stop = run(&p, &guest, BUDGET - p.retired);
            CHECK(p.branch_pc == BRAA && p.target_read_pc == TEXT &&
                  p.target_fetches == (ENTRY - TEXT) / 4 && !p.denied_pc);
        } else CHECK(p.denied_pc == END - 12);
    }
    const mp_cpu_stop end = DENY_STORE ? MP_CPU_FAULT : MP_CPU_EXIT;
    if (stop != end || p.cpu.x[0] != 42)
        fprintf(stderr, "selfrebase7: stop=%d pc=+0x%" PRIx64 " writes=%u\n",
                stop, p.cpu.pc - p.base, p.writes);
    CHECK(stop == end && p.cpu.x[0] == 42 && p.cpu.pc == p.base + (CALL ? ENTRY - 4 : END - 12));
    CHECK(p.fetches == p.retired + 1 && p.pacs == 2);
    CHECK(p.raw == SLOTS && p.writes == SLOTS && p.attempts == SLOTS + DENY_STORE && p.readback == SLOTS);
    /* Compare every byte outside the five guest stores, including padding,
     * RX text, chained metadata, TPRO, symbols and the file's full tail. */
    size_t from = 0;
    for (unsigned i = 0; i < SLOTS; ++i) {
        const unsigned off = (i + 1) * PAGE;
        CHECK(!memcmp(memory + from, original + from, off - from));
        const uint64_t value = word(memory + off, 8);
        CHECK(value == expected(&p, i));
        if (i == 1 || i == 2) {
            const uint64_t target = p.base + TEXT, slot = p.base + off;
            CHECK(mp_guest_auth_verify(&guest, value, target, slot, 0x1234, 0, 1));
            CHECK(!mp_guest_auth_verify(&guest, value, target, slot ^ PAGE, 0x1234, 0, 1));
            for (unsigned bit = 0; bit < 64; ++bit)
                CHECK(!mp_guest_auth_verify(&guest, value ^ (UINT64_C(1) << bit),
                                            target, slot, 0x1234, 0, 1));
        }
        from = off + 8;
    }
    CHECK(!memcmp(memory + from, original + from, sizeof memory - from));
    printf("selfrebase7: base=0x%" PRIx64 " fetch=%u retired=%u (PACIA=%u) reads=%u "
           "writes=%u at", p.base, p.fetches, p.retired, p.pacs, p.reads, p.writes);
    for (unsigned i = 0; i < SLOTS; ++i) printf(" +0x%" PRIx64, p.store_pc[i]);
    if (CALL)
        printf(" seal=+0x%" PRIx64 " BRAA=+0x%" PRIx64 " target=+0x%x RET=42\n",
               p.seal_pc, p.branch_pc, TEXT);
    else if (SVC)
        printf(" seal=+0x%" PRIx64 " denied=+0x%" PRIx64 " X0=42\n", p.seal_pc, p.denied_pc);
    else
        puts(" RET=42");
}

static void reject(unsigned slide, unsigned offset, unsigned bit) {
    probe p = start(slide);
    memory[offset] ^= (uint8_t)(1u << bit);
    mp_cpu_stop stop = run(&p, &guest, BUDGET);
    if (stop != MP_CPU_EXIT || p.cpu.x[0] != 64 || p.attempts || p.pacs)
        fprintf(stderr, "selfrebase7: mutation +0x%x bit %u stop=%d pc=+0x%" PRIx64 "\n",
                offset, bit, stop, p.cpu.pc - p.base);
    CHECK(stop == MP_CPU_EXIT && p.cpu.x[0] == 64 && p.cpu.pc == p.base + END - 4);
    CHECK(!p.attempts && !p.writes && !p.pacs);
    memory[offset] ^= (uint8_t)(1u << bit);
    CHECK(!memcmp(memory, original, sizeof memory));
}

static void negatives(unsigned slide) {
    for (unsigned page = 1; page <= SLOTS; ++page)
        for (unsigned bit = 0; bit < 64; ++bit)
            reject(slide, page * PAGE + bit / 8, bit % 8);
    /* Every bit of the fixup header, starts and four records. Skip the
     * linker's alignment padding and bytes after the zero-import table. */
    for (unsigned off = 0; off < 168; ++off) {
        if ((off >= 28 && off < 32) || (off >= 114 && off < 120)) continue;
        for (unsigned bit = 0; bit < 8; ++bit) reject(slide, FIXUPS + off, bit);
    }

    /* Deliberately corrupt one result after its real STR on a fresh run.
     * The seal cannot rely on store counts or register arguments alone. */
    if (SVC) {
        for (unsigned i = 1; i <= SLOTS; ++i) {
            probe bad = start(slide);
            mp_cpu_stop stop = run(&bad, &guest, BUDGET);
            CHECK(stop == MP_CPU_SVC && bad.writes == SLOTS);
            memory[i * PAGE + 7] ^= 1;
            refuse(bad, stop);
        }
    }
    probe p = start(slide);
    CHECK(run(&p, &guest, 1) == MP_CPU_LIMIT && p.retired == 1 && !p.attempts);
    CHECK(!memcmp(memory, original, sizeof memory));
    p = start(slide);
    p.const_access = p.const_ceiling = MP_IMAGE_R;
    CHECK(run(&p, &guest, BUDGET) == MP_CPU_FAULT && p.cpu.pc == p.base + STORE);
    CHECK(p.attempts == 1 && !p.writes && p.fetches == p.retired + 1);
    CHECK(!memcmp(memory, original, sizeof memory));

    p = start(slide);
    CHECK(run(&p, NULL, BUDGET) == MP_CPU_UNSUPPORTED && p.cpu.pc == p.base + PAC0);
    CHECK(!p.attempts && !p.pacs && p.fetches == p.retired + 1);
    for (unsigned j = 0; j < 2; ++j) {
        const uint64_t pc = p.cpu.pc;
        const uint64_t target = p.cpu.x[16];
        CHECK(pc == p.base + (j ? PAC1 : PAC0));
        CHECK(!pacia(&p, &(MPGuestAuth){0}));
        CHECK(!pacia(&p, &(MPGuestAuth){guest.key_lo, guest.key_hi}));
        for (unsigned r = 16; r <= 17; ++r) {
            for (unsigned bit = 0; bit < 64; ++bit) {
                probe bad = p;
                bad.cpu.x[r] ^= UINT64_C(1) << bit;
                CHECK(!pacia(&bad, &guest) && bad.cpu.pc == pc && !bad.attempts);
            }
        }
        CHECK(p.cpu.x[16] == target && p.cpu.pc == pc && !p.attempts);
        if (j == 0) {
            CHECK(pacia(&p, &guest));
            CHECK(run(&p, NULL, BUDGET) == MP_CPU_UNSUPPORTED && p.pacs == 1);
        }
    }
    CHECK(!p.attempts && !p.writes && !memcmp(memory, original, sizeof memory));
    uint8_t out[16] = {0};
    CHECK(!fetch(&p, p.base + TEXT - 4, out, 4) && !fetch(&p, p.base + END, out, 4));
    CHECK(!fetch(&p, p.base + PAGE, out, 4) && !fetch(&p, p.base + FIXUPS, out, 4));
    CHECK(!load(&p, p.base - 1, out, 1) && !load(&p, p.base + FIXUPS + 175, out, 2));
}

int main(void) {
    census();
    for (unsigned i = 0; i < 2; ++i) {
        success(i);
        negatives(i);
        if (CALL) modified_slot(i);
    }
    puts("PASS: two slides, 3168 guest rejections before PACIA or store; "
         "bounded, locked, key and modifier controls");
    return 0;
}
