#ifndef MACPAD_MP_TRACE_H
#define MACPAD_MP_TRACE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MP_TRACE_CAPACITY 256u

typedef enum {
    MP_TRACE_START = 1, MP_TRACE_RUN, MP_TRACE_YIELD,
    MP_TRACE_SEND, MP_TRACE_RECEIVE, MP_TRACE_BLOCK,
    MP_TRACE_WAKE, MP_TRACE_EXIT, MP_TRACE_FAULT
} mp_trace_event_t;

typedef enum {
    MP_TRACE_OK = 0, MP_TRACE_FULL, MP_TRACE_INVALID, MP_TRACE_IO
} mp_trace_status_t;

typedef struct {
    mp_trace_event_t event;
    uint32_t task;
    uint32_t value;
} mp_trace_entry_t;

/* Single writer. Zero-initialize or reset before use. Treat fields as read-only. */
typedef struct {
    mp_trace_entry_t entries[MP_TRACE_CAPACITY];
    size_t count;
    uint64_t dropped;
} mp_trace_t;

void mp_trace_reset(mp_trace_t *trace);

/* Keep the first events, counting valid overflow attempts without overwriting. */
mp_trace_status_t mp_trace_record(mp_trace_t *trace, mp_trace_event_t event,
                                  uint32_t task, uint32_t value);

/* Write events and a final summary to a writable byte stream; flush, don't close.
 * MP_TRACE_IO may leave a partial export. Export never consumes the records. */
mp_trace_status_t mp_trace_export_jsonl(const mp_trace_t *trace, FILE *output);

#endif
