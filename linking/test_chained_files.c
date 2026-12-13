/* Mutation checks for this repository's own chained mp-probe and dylib. */
#include "mp_link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "chained files line %d: %s\n", __LINE__, #test); exit(1); \
} } while (0)

typedef struct {
    mp_image image;
    size_t size;
    uint8_t *file;
    uint64_t slide;
} input;

static input load(const char *path, uint64_t slide) {
    const size_t limit = 4 * 1024 * 1024;
    input f = {.slide = slide, .file = malloc(limit + 1)};
    FILE *src = fopen(path, "rb");
    CHECK(src && f.file);
    f.size = fread(f.file, 1, limit + 1, src);
    CHECK(f.size && f.size <= limit && !ferror(src) && feof(src));
    CHECK(!fclose(src));
    return f;
}

static void open_image(input *f) {
    CHECK(mp_image_open(&f->image, f->file, f->size, f->slide));
    CHECK(f->image.chained.size >= 32 && !f->image.linked);
}

static size_t location(const mp_image *image, uint64_t address) {
    for (size_t i = 0; i < image->segment_count; ++i) {
        const mp_image_segment *s = &image->segments[i];
        if (s->bytes && s->filesize >= 8 && address >= s->vmaddr &&
            address - s->vmaddr <= s->filesize - 8)
            return (size_t)(s->fileoff + (address - s->vmaddr));
    }
    CHECK(0);
    return 0;
}

static uint64_t read_pointer(mp_image *image, uint64_t address) {
    uint8_t bytes[8];
    CHECK(mp_image_read(image, address, bytes, sizeof bytes));
    uint64_t result = 0;
    for (unsigned i = 0; i < 8; ++i) result |= (uint64_t)bytes[i] << (8 * i);
    return result;
}

static void unchanged(input *f) {
    CHECK(!f->image.linked);
    for (size_t i = 0; i < f->image.segment_count; ++i) {
        const mp_image_segment *s = &f->image.segments[i];
        if (s->bytes) CHECK(!memcmp(s->bytes, f->file + s->fileoff, (size_t)s->filesize));
    }
}

static void mutate(input *app, input *lib, input *victim, size_t offset, uint8_t mask) {
    CHECK(offset < victim->size);
    victim->file[offset] ^= mask; /* Only while both mappings are closed. */
    open_image(app);
    open_image(lib);
    CHECK(!mp_link_pair(&app->image, &lib->image, NULL, 0));
    unchanged(app);
    unchanged(lib);
    mp_image_close(&app->image);
    mp_image_close(&lib->image);
    victim->file[offset] ^= mask;
}

static void link_fresh(input *app, input *lib) {
    open_image(app);
    open_image(lib);
    mp_image *a = &app->image, *b = &lib->image;
    uint64_t fn;
    CHECK(mp_link_export(b, "_mp_accumulate", &fn));
    CHECK(mp_link_pair(a, b, NULL, 0) && a->linked && b->linked);
    CHECK(!mp_link_pair(a, b, NULL, 0));
    CHECK(read_pointer(a, a->got_addr) == fn);
    CHECK(read_pointer(b, b->data_addr + 8) == b->data_addr + 16);
    CHECK(read_pointer(b, b->data_addr + 16) == b->data_addr);
    mp_image_close(a);
    mp_image_close(b);
}

int main(int argc, char **argv) {
    CHECK(argc == 3);
    input app = load(argv[1], 0x400000), lib = load(argv[2], UINT64_C(0x200000000));
    open_image(&app);
    open_image(&lib);
    CHECK(app.image.got_size == 8 && lib.image.data_size == 24);
    const size_t got = location(&app.image, app.image.got_addr);
    const size_t first = location(&lib.image, lib.image.data_addr + 8);
    const size_t header = app.image.chained.offset;
    const size_t trie = lib.image.exports.offset;
    mp_image_close(&app.image);
    mp_image_close(&lib.image);
    link_fresh(&app, &lib);
    mutate(&app, &lib, &app, header, 1);      /* unsupported header */
    mutate(&app, &lib, &app, header + 8, 1);  /* imports boundary */
    mutate(&app, &lib, &app, got, 1);         /* missing import index */
    mutate(&app, &lib, &app, got + 4, 1);     /* reserved bit */
    mutate(&app, &lib, &app, got + 6, 0x10);  /* next points into padding */
    mutate(&app, &lib, &lib, first + 6, 8);   /* half-slot step */
    mutate(&app, &lib, &lib, first + 7, 0x40); /* page escape */
    mutate(&app, &lib, &lib, first + 8 + 4, 0x10); /* tagged second rebase */
    mutate(&app, &lib, &lib, trie, 0x7f);     /* unresolved trie after rebases */
    lib.slide += 0x4000;
    link_fresh(&app, &lib);
    free(app.file);
    free(lib.file);
    puts("linking: real chained pair survived nine atomic failures and a fresh second slide");
    return 0;
}
