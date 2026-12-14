#ifndef MP_TEST_PAGES_H
#define MP_TEST_PAGES_H

/* Test-only, self-authored metadata. Neither page contains executable code. */
#define REGION UINT64_C(0x180000000)
#define DIR "/Examples/Caches"
#define MEMBER DIR "/Cache64e"
static uint8_t pages[2][PAGE];

static void put(uint8_t *p, uint64_t value, unsigned n) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(value >> (i * 8));
}

static void headers(void) {
    memset(pages, 0, sizeof pages);
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t *p = pages[i];
        memcpy(p, "dyld_v1  arm64e", 16);
        put(p + 16, 552, 4);
        put(p + 20, 1, 4);
        p[88] = (uint8_t)(i + 1);
        p[103] = 0x81;
        put(p + 104, 2, 8);
        put(p + 216, 1, 4);
        put(p + 224, REGION, 8);
        put(p + 232, 2 * PAGE, 8);
        put(p + 456, 1, 4);
        put(p + 552, REGION + i * PAGE, 8);
        put(p + 560, PAGE, 8);
        put(p + 576, 1, 4);
        put(p + 580, 1, 4);
        for (unsigned j = 1024; j < PAGE; ++j) p[j] = (uint8_t)(i + 7 * j);
    }
    put(pages[0] + 392, 640, 4);
    put(pages[0] + 396, 1, 4);
    memcpy(pages[0] + 640, pages[1] + 88, 16);
    put(pages[0] + 656, PAGE, 8);
    memcpy(pages[0] + 664, ".01", 4);
}

#endif
