/* Freestanding guest, with a complete fixture frame as input. Advance
   past header, count, argument pointers and their null, then past envp.
   The entries themselves are opaque: no string is dereferenced. */
const unsigned long *mp_find_metadata(const unsigned long *frame)
{
    const unsigned long *cursor = frame + 3 + frame[1];
    while (*cursor++) {}
    return cursor;
}
