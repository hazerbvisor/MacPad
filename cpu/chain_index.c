/* Isolated ARM64 guest traversal. The caller validated all record extents
   and counts; this is a CPU workload, not a file parser. */
unsigned mp_first_offset(const volatile unsigned *starts, unsigned segment, unsigned page)
{
    const unsigned delta = starts[segment + 1ul];
    if (!delta) return 0xffff;
    const volatile unsigned short *first = (const volatile unsigned short *)
        ((const volatile unsigned char *)starts + delta + 22);
    return first[page];
}
