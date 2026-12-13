/* Compile for arm64 only. The test interpreter supplies a synthetic byte
   at this guest address; never call this function as native host code. */
unsigned mp_clock_flag(void)
{
    return *(volatile const unsigned char *)0xfffffc091UL;
}
