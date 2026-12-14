/* Original ARM64 guest only. The SVC is a synthetic scheduler yield. */
static volatile unsigned long *thread_slots(void)
{
    volatile unsigned long *base;
    __asm__ volatile("mrs %0, TPIDRRO_EL0" : "=r" (base));
    return base;
}

unsigned long mp_guest_roundtrip(unsigned long value)
{
    thread_slots()[1] = value;
    __asm__ volatile("svc #0x80" ::: "memory");
    return thread_slots()[1] + 1;
}
