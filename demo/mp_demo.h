#ifndef MP_DEMO_H
#define MP_DEMO_H
#include <stdio.h>
/* Returns zero only after the self-authored two-task session passes. */
int mp_guest_smoke(void);
int mp_guest_smoke_trace(FILE *output);
int mp_guest_memory_smoke(void);
#endif
