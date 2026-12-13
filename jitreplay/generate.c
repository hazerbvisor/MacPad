/* Offline only: translate the original fixture's captured arithmetic, then
 * leave code placement and symbol resolution to the ordinary system linker. */
#include "mp_replay_table.h"
#include "../jitcache/mp_jitcache.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t key[MP_REPLAY_BYTES], code[MP_JITCACHE_MAX_OUTPUT];
    size_t size, emitted;
} block;

static block blocks[MP_REPLAY_UNIQUE];
static size_t count;

static int add_block(const uint8_t *key, size_t size)
{
    if (!size || (size & 3)) return 0;
    for (size_t i = 0; i < count; ++i)
        if (size == blocks[i].size && !memcmp(key, blocks[i].key, size)) return 1;
    if (count == MP_REPLAY_UNIQUE) return 0;
    block *b = &blocks[count];
    b->emitted = mp_cpu_emit_arm64(key, size, b->code, sizeof b->code);
    if (!b->emitted || (b->emitted & 3)) return 0;
    memcpy(b->key, key, size);
    b->size = size;
    ++count;
    return 1;
}

/* Read a byte at a time so a NUL or truncated final record can't be silently
 * accepted as a shorter, otherwise valid block. No locale-dependent parsing. */
static int parse(FILE *input)
{
    uint8_t key[MP_REPLAY_BYTES];
    size_t lines = 0, digits = 0;
    int c;
    while ((c = fgetc(input)) != EOF) {
        if (lines == MP_REPLAY_LINES) return 0;
        if (c == '\n') {
            if ((digits & 1) || !add_block(key, digits / 2)) return 0;
            digits = 0;
            ++lines;
            continue;
        }
        if (digits == 2 * sizeof key) return 0;
        unsigned value;
        if ('0' <= c && c <= '9') value = (unsigned)(c - '0');
        else if ('a' <= c && c <= 'f') value = (unsigned)(c - 'a') + 10;
        else return 0;
        if (digits & 1) key[digits / 2] |= (uint8_t)value;
        else key[digits / 2] = (uint8_t)(value << 4);
        ++digits;
    }
    return !ferror(input) && !digits && lines != 0;
}

static void write_assembly(FILE *out)
{
    fputs("#if !defined(__aarch64__) || defined(__AARCH64EB__)\n"
          "#error expected little-endian ARM64\n#endif\n"
          "#ifdef __APPLE__\n#define SYMBOL(x) _##x\n#define WORD .long\n"
          "#else\n#define SYMBOL(x) x\n#define WORD .inst\n#endif\n.text\n", out);
    for (size_t i = 0; i < count; ++i) {
        const block *b = &blocks[i];
        fprintf(out, ".p2align 2\n.globl SYMBOL(mp_replay_leaf_%zu)\n"
                     "#ifndef __APPLE__\n.type mp_replay_leaf_%zu, %%function\n#endif\n"
                     "SYMBOL(mp_replay_leaf_%zu):\n", i, i, i);
        for (size_t j = 0; j < b->emitted; j += 4)
            fprintf(out, " WORD 0x%02x%02x%02x%02x\n", (unsigned)b->code[j + 3],
                    (unsigned)b->code[j + 2], (unsigned)b->code[j + 1], (unsigned)b->code[j]);
        fprintf(out, "#ifndef __APPLE__\n.size mp_replay_leaf_%zu, .-mp_replay_leaf_%zu\n"
                     "#endif\n", i, i);
    }
    fputs("#ifndef __APPLE__\n.section .note.GNU-stack,\"\",%progbits\n#endif\n", out);
}

static void write_table(FILE *out)
{
    fputs("#include \"mp_replay_table.h\"\n", out);
    for (size_t i = 0; i < count; ++i) {
        fprintf(out, "extern void mp_replay_leaf_%zu(mp_cpu *);\n"
                     "static const uint8_t key_%zu[] = {", i, i);
        for (size_t j = 0; j < blocks[i].size; ++j)
            fprintf(out, "0x%02x,", (unsigned)blocks[i].key[j]);
        fputs("};\n", out);
    }
    fputs("const mp_replay_entry mp_replay_table[] = {\n", out);
    for (size_t i = 0; i < count; ++i)
        fprintf(out, "    {key_%zu, sizeof key_%zu, mp_replay_leaf_%zu},\n", i, i, i);
    fputs("};\nconst size_t mp_replay_count = sizeof mp_replay_table / sizeof *mp_replay_table;\n",
          out);
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fputs("usage: generate TRACE.hex NEW_BLOCKS.S NEW_TABLE.c\n", stderr);
        return 2;
    }
    FILE *input = fopen(argv[1], "rb");
    if (!input) { perror(argv[1]); return 1; }
    const int valid = parse(input);
    if (fclose(input) != 0 || !valid) {
        fputs("malformed, unsupported or over-limit arithmetic trace\n", stderr);
        return 1;
    }
    FILE *assembly = fopen(argv[2], "wbx");
    if (!assembly) { perror(argv[2]); return 1; }
    FILE *table = fopen(argv[3], "wbx");
    if (!table) {
        perror(argv[3]);
        fclose(assembly);
        remove(argv[2]);
        return 1;
    }
    write_assembly(assembly);
    write_table(table);
    int failed = ferror(assembly) || ferror(table);
    if (fclose(assembly) != 0) failed = 1;
    if (fclose(table) != 0) failed = 1;
    if (failed) {
        fputs("could not finish generated replay files\n", stderr);
        remove(argv[2]);
        remove(argv[3]);
        return 1;
    }
    printf("jitreplay: %zu distinct arithmetic blocks translated offline\n", count);
    return 0;
}
