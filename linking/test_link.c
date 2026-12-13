#include "mp_link.h"

#include <stdio.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; \
} } while (0)

/* Small hand-written metadata allows mutation without a host linker.
 * The separate integration test consumes the real, normally linked files. */
int main(void) {
    uint8_t imports[] = {0x40, '_', 'f', 0, 0x51, 0x11, 0x70, 0, 0x90, 0, 0, 0};
    uint8_t file[] = {
        0, 1, '_', 0, 5, 0, 1, 'f', 0, 10, 2, 0, 4, 0,
        0x11, 0x21, 0, 0x51, 0, 0, 0, 0
    };
    uint8_t got[16] = {0}, text[16] = {0}, init[16] = {8};
    mp_image app = {
        .file = imports, .size = sizeof imports, .filetype = MP_IMAGE_EXECUTE,
        .dependency_count = 1, .dependencies = {"@executable_path/libTest.dylib"},
        .segment_count = 1,
        .segments = {{.vmaddr = 0x10000, .vmsize = 16, .initprot = 3, .bytes = got}},
        .bind = {0, sizeof imports}
    };
    mp_image lib = {
        .file = file, .size = sizeof file, .filetype = MP_IMAGE_DYLIB,
        .install_name = "@executable_path/libTest.dylib",
        .base = 0x4000, .slide = 0x4000, .segment_count = 2,
        .segments = {{.vmaddr = 0x4000, .vmsize = 16, .initprot = 5, .bytes = text},
                     {.vmaddr = 0x8000, .vmsize = 16, .initprot = 3, .bytes = init}},
        .exports = {0, 14}, .rebase = {14, 8}
    };
    char error[320];
    uint64_t address = 9;
    CHECK(!mp_link_pair(&app, NULL, error, sizeof error));
    CHECK(strstr(error, app.dependencies[0]) != NULL);
    lib.install_name[0] = '!';
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    CHECK(strstr(error, app.dependencies[0]) != NULL);
    lib.install_name[0] = '@';
    CHECK(!mp_link_export(&lib, "_", &address));
    CHECK(!mp_link_export(&lib, "_ff", &address));
    for (unsigned i = 0; i < 14; ++i) {
        lib.exports.size = i;
        CHECK(!mp_link_export(&lib, "_f", &address));
    }
    lib.exports.size = 14;
    file[9] = 5; /* loop to parent */
    CHECK(!mp_link_export(&lib, "_f", &address));
    file[9] = 10;
    file[11] = 8; /* unsupported re-export */
    CHECK(!mp_link_export(&lib, "_f", &address));
    file[11] = 0;
    file[12] = 32; /* outside every mapped span */
    CHECK(!mp_link_export(&lib, "_f", &address));
    file[12] = 4;
    CHECK(address == 9 && mp_link_export(&lib, "_f", &address) && address == 0x4004);

    for (unsigned i = 0; i < 10; ++i) {
        app.bind.size = i;
        CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    }
    app.bind.size = sizeof imports;
    imports[9] = 0x90; /* two valid binds then a malformed tail */
    imports[10] = 0xff;
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    imports[9] = imports[10] = 0;
    imports[7] = 12; /* crosses a segment */
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    imports[7] = 0;
    imports[5] = 0x12; /* wrong ordinal */
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    imports[5] = 0x11;
    imports[2] = 'g'; /* unresolved symbol */
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    imports[2] = 'f';
    app.segments[0].initprot = 5;
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    app.segments[0].initprot = 3;
    app.bind.offset = UINT32_MAX;
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    app.bind.offset = 0;
    lib.rebase.size = 4; /* missing DONE */
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    lib.rebase.size = 8;
    file[17] = 0x60;
    file[18] = 0xff;
    file[19] = 0x7f; /* excessive repetition count */
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    file[17] = 0x51;
    file[18] = file[19] = 0;
    uint8_t overflow[12] = {0x70};
    memset(overflow + 1, 0xff, 10);
    app.file = overflow;
    CHECK(!mp_link_pair(&app, &lib, error, sizeof error));
    app.file = imports;
    CHECK(!memcmp(got, (uint8_t[16]){0}, 16) && !memcmp(init, (uint8_t[16]){8}, 16));
    CHECK(mp_link_pair(&app, &lib, error, sizeof error) && !error[0]);
    CHECK(!memcmp(got, ((uint8_t[16]){4, 0x40}), 16));
    CHECK(!memcmp(init, ((uint8_t[16]){8, 0x40}), 16));
    puts("linking: private dependency, export trie, atomic rebases and binds passed");
    return 0;
}
