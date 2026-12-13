/* Freestanding guest: spill the candidate header in an over-aligned
   local slot, then return the 16-byte boundary plus the argument count. */
unsigned long mp_align_frame(unsigned long header, unsigned long argc)
{
    _Alignas(32) volatile unsigned long saved = header;
    return (saved & ~15ul) + argc;
}
