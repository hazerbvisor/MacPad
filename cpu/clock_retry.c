/* Freestanding ARM64 guest test. Never execute as host code. Two samples
   must agree around the virtual absolute-time service before returning. */
unsigned long mp_clock_retry(void)
{
    const volatile unsigned long *offset = (const volatile unsigned long *)0xfffffc098UL;
    for (;;) {
        const unsigned long first = *offset;
        register unsigned long absolute __asm__("x0");
        __asm__ volatile ("mov w16, #-3\n\tsvc #0x80"
                          : "=r"(absolute) : : "x16", "memory", "cc");
        if (*offset == first) return absolute + first;
    }
}
