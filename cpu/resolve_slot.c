/* Freestanding guest exercise: only touch an active table, and never
   consume a slot value unless its flags mark it resolved. */
unsigned long mp_resolve_slot(unsigned long table_flags,
                              const volatile unsigned long *slot)
{
    if (!(table_flags & (1ul << 63))) return 0;
    if (!(slot[0] & (1ul << 7))) return 0;
    return slot[1];
}
