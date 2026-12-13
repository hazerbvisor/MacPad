/* Isolated ARM64 guest traversal. The caller validated single-start page
   records and counts; this is a CPU workload, not a file parser. */
unsigned long mp_first_address(const volatile unsigned *starts, unsigned segment,
                               unsigned page, unsigned long base)
{
    const unsigned delta = starts[segment + 1ul];
    if (!delta) return 0;
    const volatile unsigned short *info = (const volatile unsigned short *)
        ((const volatile unsigned char *)starts + delta);
    const unsigned first = info[page + 11ul]; /* page_start at byte 22 */
    if (first == 0xffff) return 0;
    return base + (page * info[2]) + first; /* page_size at byte 4 */
}
