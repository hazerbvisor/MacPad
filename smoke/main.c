#include <stdio.h>
#include <string.h>
#include "mp_demo.h"

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--trace") == 0) return mp_guest_smoke_trace(stdout);
    if (argc != 1) {
        fputs("Usage: macpad-smoke [--trace]\n", stderr);
        return 2;
    }
    if (mp_guest_smoke()) {
        fputs("MacPad guest runtime smoke test failed\n", stderr);
        return 1;
    }
    puts("PASS: synthetic ARM64 guests blocked, woke, exchanged ping/pong, and exited");
    const int memory = mp_guest_memory_smoke();
    if (memory) {
        fprintf(stderr, "MacPad guest memory test failed (code %d)\n", memory);
        return 1;
    }
    puts("PASS: private ARM64 stacks, shared-map thread data across yield/return; invalid memory and service buffers faulted");
    return 0;
}
