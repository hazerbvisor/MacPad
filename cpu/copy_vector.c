/* Freestanding guest input. Move a bounded startup vector without
   dereferencing any of its elements. No imports, assembly or SDK. */
unsigned long mp_copy_vector(volatile unsigned long *out,
                             const volatile unsigned long *in, unsigned long count)
{
    unsigned long checksum = 0;
    while (count) {
        const unsigned long value = *in++;
        *out++ = value;
        checksum ^= value;
        --count;
    }
    return checksum;
}
