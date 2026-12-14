#include "gate.h"

#include <string.h>

enum { STOPPED, REBASE, SUSPENDED, PUBLISHED };
enum { EMPTY, RAW, TARGET, SIGNED, INSTALLED, RELOADED };

static uint64_t le(const uint8_t *p, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static int overlap(const void *a, size_t na, const void *b, size_t nb) {
    const uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= y ? y - x < na : x - y < nb;
}

static uint64_t live(const mp_ia_gate *g, const mp_ia_slot *s) {
    const mp_reloc12_input *in = &g->map.raw;
    return le(g->map.live + (size_t)(s->slot - in->base - in->data_offset), 8);
}

static int is_target(const mp_ia_gate *g, uint64_t pc) {
    for (size_t i = 0; i < g->count; ++i)
        if (g->slots[i].target == pc) return 1;
    return 0;
}

int mp_ia_begin(mp_ia_gate *g, mp_cpu *cpu, const mp_ia_spec *m) {
    if (!g) return 0;
    if ((cpu && overlap(g, sizeof *g, cpu, sizeof *cpu)) ||
        (m && (overlap(g, sizeof *g, m, sizeof *m) ||
        (m->expected && overlap(g, sizeof *g, m->expected, sizeof *m->expected)) ||
        (m->text && overlap(g, sizeof *g, m->text, m->text_size)) ||
        (m->raw.encoded && overlap(g, sizeof *g, m->raw.encoded, m->raw.data_size)) ||
        (m->live && overlap(g, sizeof *g, m->live, m->live_size))))) return 0;
    *g = (mp_ia_gate){0};
    mp_reloc12_plan plan;
    if (!cpu || !m || !m->text || !m->live || !m->expected || !m->fetch ||
        !m->read || !m->write || !(m->guest_key.key_hi | m->guest_key.key_lo) ||
        !mp_reloc12_read(&m->raw, &plan) || plan.count == 0 ||
        plan.count != m->expected->count || m->live_size != m->raw.data_size ||
        m->text_size != m->raw.text_size ||
        overlap(m->live, m->live_size, m->raw.encoded, m->raw.data_size) ||
        overlap(m->live, m->live_size, m->text, m->text_size) ||
        memcmp(m->live, m->raw.encoded, m->live_size) ||
        (cpu->pc & 3) || cpu->pc - m->raw.base - m->raw.text_offset > m->text_size - 4)
        return 0;
    /* The chain supplies addresses; the independent manifest supplies
     * permission. Equal count alone or an in-range target is insufficient. */
    for (size_t i = 0; i < plan.count; ++i) {
        const mp_reloc12_record *r = &plan.records[i], *e = &m->expected->records[i];
        if (r->authenticated != 1 || e->authenticated != 1 ||
            r->addr_div != 1 || e->addr_div != 1 || r->key != MP_R12_IA ||
            e->key != MP_R12_IA || r->diversity != e->diversity ||
            r->slot_offset != e->slot_offset || r->target_offset != e->target_offset ||
            cpu->pc == m->raw.base + r->target_offset) return 0;
        g->slots[i] = (mp_ia_slot){
            .slot = m->raw.base + r->slot_offset,
            .target = m->raw.base + r->target_offset, .diversity = r->diversity,
            .raw = le(m->raw.encoded + (size_t)(r->slot_offset - m->raw.data_offset), 8)
        };
    }
    g->map = *m;
    g->cpu = cpu;
    g->count = plan.count;
    g->next_pc = cpu->pc;
    g->state = REBASE;
    return 1;
}

static int valid(const mp_ia_gate *g, const mp_ia_slot *s) {
    return s->phase == INSTALLED && live(g, s) == s->signed_value &&
        mp_guest_auth_verify(&g->map.guest_key, s->signed_value, s->target,
                             s->slot, s->diversity, MP_R12_IA, 1);
}

int mp_ia_after_protection(mp_ia_gate *g) {
    if (!g || g->state != SUSPENDED) return 0;
    g->state = STOPPED;
    if (g->cpu->pc != g->next_pc || g->stores != g->count) return 0;
    for (size_t i = 0; i < g->count; ++i)
        if (!valid(g, &g->slots[i])) return 0;
    g->state = PUBLISHED;
    return 1;
}

typedef struct {
    mp_ia_gate *g;
    uint32_t insn;
    mp_ia_origin loaded;
} step;

static int fetch(void *ctx, uint64_t pc, uint8_t *out, size_t n) {
    step *t = ctx;
    const mp_ia_gate *g = t->g;
    const mp_ia_spec *m = &g->map;
    const uint64_t off = pc - m->raw.base - m->raw.text_offset;
    if (n != 4 || off > m->text_size - n || pc != g->next_pc ||
        (!g->authenticated_entry && is_target(g, pc)) ||
        m->fetch(m->context, pc, out, n) != 1 || memcmp(m->text + off, out, n)) return 0;
    t->insn = (uint32_t)le(out, n);
    return 1;
}

/* Refuse partial, pair, untracked, unaligned or cross-boundary accesses
 * anywhere in this dedicated aperture. All other accesses are still gated
 * by the caller's independent mapper. */
static int access_slot(step *t, uint64_t addr, uint8_t *data, size_t n, int writing) {
    mp_ia_gate *g = t->g;
    const mp_ia_spec *m = &g->map;
    const uint64_t lo = m->raw.base + m->raw.data_offset;
    if (!n || n - 1 > UINT64_MAX - addr) return 0;
    if (addr >= lo + m->live_size || addr + (n - 1) < lo)
        return (writing ? m->write : m->read)(m->context, addr, data, n);
    const unsigned d = t->insn & 31;
    if (n != 8 || d == 31 || (t->insn & 0xffc00000u) !=
        (writing ? 0xf9000000u : 0xf9400000u)) return 0;
    size_t i = 0;
    while (i < g->count && addr != g->slots[i].slot) ++i;
    if (i == g->count) return 0;
    mp_ia_slot *s = &g->slots[i];
    if (writing) {
        /* Only a witnessed PACIA result carried by this STR's source
         * register can be installed. No host-side relocation write. */
        if (g->state != REBASE || s->phase != SIGNED || live(g, s) != s->raw ||
            g->origin[d].stage != SIGNED || g->origin[d].index != i ||
            le(data, n) != s->signed_value || m->write(m->context, addr, data, n) != 1)
            return 0;
        s->phase = INSTALLED; /* installed; no reload witness until an actual LDR */
        ++g->stores;
        return 1;
    }
    if (g->state == REBASE) {
        if (s->phase != EMPTY || live(g, s) != s->raw) return 0;
    } else if (!valid(g, s)) return 0;
    if (m->read(m->context, addr, data, n) != 1 || le(data, n) != live(g, s)) return 0;
    t->loaded = (mp_ia_origin){g->state == REBASE ? RAW : RELOADED, (uint8_t)i};
    if (g->state == REBASE) s->phase = RAW;
    return 1;
}

static int read_data(void *ctx, uint64_t a, uint8_t *buf, size_t n) {
    return access_slot(ctx, a, buf, n, 0);
}

static int write_data(void *ctx, uint64_t a, uint8_t *buf, size_t n) {
    return access_slot(ctx, a, buf, n, 1);
}

static void forget(mp_ia_gate *g) {
    memset(g->origin, 0, sizeof g->origin);
    g->window = 0;
}

/* Conservative value-flow policy, not an architectural requirement. A
 * supported but unclassified instruction kills all register evidence,
 * even if the bits happen to stay identical. Commit only after retirement. */
static void observe(const step *t, const mp_cpu *before) {
    mp_ia_gate *g = t->g;
    const uint32_t w = t->insn;
    const unsigned d = w & 31, n = (w >> 5) & 31, m = (w >> 16) & 31;
    const int mov = (w & 0xffe0ffe0u) == 0xaa0003e0u;
    if (g->state == PUBLISHED) {
        /* An LDR may be followed by at most two modifier-building moves,
         * neither of which may write back to the signed pointer register. */
        if (g->window && (mov || (w & 0xffe00000u) == 0xf2e00000u)) {
            if (d < 31) g->origin[d] = (mp_ia_origin){0};
            --g->window;
        } else {
            forget(g);
            if (t->loaded.stage == RELOADED) {
                g->origin[d] = t->loaded;
                g->window = 2;
            }
        }
        return;
    }
    mp_ia_origin tag = {0};
    if ((w & 0xffc00000u) == 0xf9400000u) { /* LDR Xt,[Xn,#imm] */
        tag = t->loaded;
    } else if ((w & 0xffe0fc00u) == 0x8b204000u) { /* ADD Xd,Xn,Wm,UXTW */
        if (d < 31 && n < 31 && m < 31 && g->origin[m].stage == RAW) {
            const unsigned i = g->origin[m].index;
            const mp_ia_slot *s = &g->slots[i];
            if (s->phase == RAW && before->x[n] == g->map.raw.base &&
                before->x[m] == s->raw && g->cpu->x[d] == s->target)
                tag = (mp_ia_origin){TARGET, (uint8_t)i};
        }
    } else if (mov) {
        if (m < 31 && g->origin[m].stage == SIGNED) tag = g->origin[m];
    } else if ((w & 0xffc00000u) == 0xf9000000u || /* STR unsigned offset */
               (w & 0x7f00001fu) == 0x6b00001fu || /* CMP shifted reg */
               (w & 0x7f00001fu) == 0x7100001fu || /* CMP immediate */
               ((w & 0xff000010u) == 0x54000000u && g->cpu->pc == before->pc + 4)) {
        return; /* no GPR write or nonsequential control transfer */
    } else if ((w & 0x7f800000u) != 0x52800000u && /* MOVZ */
               (w & 0x7f800000u) != 0x72800000u && /* MOVK */
               (w & 0xffc00000u) != 0xd3400000u && /* UBFM */
               (w & 0xff200000u) != 0xaa000000u && /* ORR shifted */
               (w & 0xff200000u) != 0x8b000000u) { /* ADD shifted */
        forget(g);
        return;
    }
    if (d < 31) g->origin[d] = tag;
}

/* Successful register forms only: PACIA Xd,Xn and BRAA Xn,Xm. No hints,
 * SP/ZR, branch-with-link, alternate keys, masking or substitute targets. */
static int auth(mp_ia_gate *g, uint32_t w) {
    const int sign = (w & 0xfffffc00u) == 0xdac10000u;
    if (!sign && (w & 0xfffffc00u) != 0xd71f0800u) return 0;
    const unsigned ptr = sign ? w & 31 : (w >> 5) & 31;
    const unsigned mod = sign ? (w >> 5) & 31 : w & 31;
    if (ptr == 31 || mod == 31 || ptr == mod) return 0;
    mp_cpu *c = g->cpu;
    mp_ia_origin *origin = &g->origin[ptr];
    if (origin->stage != (sign ? TARGET : RELOADED)) return 0;
    mp_ia_slot *s = &g->slots[origin->index];
    if (c->x[mod] != (((uint64_t)s->diversity << 48) | s->slot)) return 0;
    if (sign) {
        uint64_t signed_value;
        if (g->state != REBASE || s->phase != RAW || live(g, s) != s->raw ||
            c->x[ptr] != s->target ||
            !mp_guest_auth_sign(&g->map.guest_key, s->target, s->slot,
                                s->diversity, MP_R12_IA, 1, &signed_value)) return 0;
        s->phase = SIGNED;
        s->signed_value = c->x[ptr] = signed_value;
        origin->stage = SIGNED;
        c->pc += 4;
        ++g->signs;
    } else {
        if (g->state != PUBLISHED || c->x[ptr] != s->signed_value || !valid(g, s)) return 0;
        forget(g);
        c->pc = s->target; /* from the matched plan, never a stripped signed word */
        g->authenticated_entry = 1;
        ++g->branches;
    }
    return 1;
}

mp_cpu_stop mp_ia_step(mp_ia_gate *g) {
    if (!g || (g->state != REBASE && g->state != PUBLISHED)) return MP_CPU_FAULT;
    const mp_cpu before = *g->cpu;
    step t = {.g = g};
    mp_cpu_stop stop = mp_cpu_run_mapped(g->cpu, 1, fetch, read_data, write_data, &t);
    g->authenticated_entry = 0;
    if (stop == MP_CPU_LIMIT) {
        observe(&t, &before);
    } else if (stop == MP_CPU_UNSUPPORTED && g->cpu->pc == before.pc && auth(g, t.insn)) {
        stop = MP_CPU_LIMIT;
    } else {
        forget(g);
        g->state = stop == MP_CPU_SVC && g->state == REBASE ? SUSPENDED : STOPPED;
    }
    g->next_pc = g->cpu->pc;
    return stop;
}
