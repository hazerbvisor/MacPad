/* Freestanding guest input only. The harness supplies a short, prevalidated
   chain of aligned, unbound 64-bit offset records. No file parsing here. */
unsigned long mp_rebase_plain(volatile unsigned char *cursor, unsigned long base)
{
    unsigned long count = 0;
    for (;;) {
        volatile unsigned long *slot = (volatile unsigned long *)cursor;
        const unsigned long word = *slot;
        const unsigned long tag = ((word >> 36) & 255ul) << 56;
        *slot = base + (tag | (word & 0xffffffffful));
        ++count;
        const unsigned long units = (word >> 51) & 4095ul;
        if (!units) return count;
        cursor += units * 4;
    }
}
