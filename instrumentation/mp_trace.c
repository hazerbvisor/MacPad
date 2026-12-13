#include "mp_trace.h"

#include <inttypes.h>
#include <string.h>

static const char *event_name(mp_trace_event_t event) {
    switch (event) {
        case MP_TRACE_START:   return "start";
        case MP_TRACE_RUN:     return "run";
        case MP_TRACE_YIELD:   return "yield";
        case MP_TRACE_SEND:    return "send";
        case MP_TRACE_RECEIVE: return "receive";
        case MP_TRACE_BLOCK:   return "block";
        case MP_TRACE_WAKE:    return "wake";
        case MP_TRACE_EXIT:    return "exit";
        case MP_TRACE_FAULT:   return "fault";
        default:               return NULL;
    }
}

void mp_trace_reset(mp_trace_t *trace) {
    if (trace != NULL) memset(trace, 0, sizeof *trace);
}

mp_trace_status_t mp_trace_record(mp_trace_t *trace, mp_trace_event_t event,
                                  uint32_t task, uint32_t value) {
    if (!trace || trace->count > MP_TRACE_CAPACITY || !event_name(event))
        return MP_TRACE_INVALID;
    if (trace->count == MP_TRACE_CAPACITY) {
        if (trace->dropped < UINT64_MAX) ++trace->dropped;
        return MP_TRACE_FULL;
    }
    trace->entries[trace->count++] = (mp_trace_entry_t){event, task, value};
    return MP_TRACE_OK;
}

mp_trace_status_t mp_trace_export_jsonl(const mp_trace_t *trace, FILE *output) {
    if (!trace || !output || trace->count > MP_TRACE_CAPACITY)
        return MP_TRACE_INVALID;
    for (size_t i = 0; i < trace->count; ++i)
        if (!event_name(trace->entries[i].event)) return MP_TRACE_INVALID;
    if (ferror(output)) return MP_TRACE_IO;
    for (size_t i = 0; i < trace->count; ++i) {
        const mp_trace_entry_t *entry = &trace->entries[i];
        if (fprintf(output,
                    "{\"seq\":%zu,\"event\":\"%s\",\"task\":%" PRIu32
                    ",\"value\":%" PRIu32 "}\n",
                    i, event_name(entry->event), entry->task, entry->value) < 0)
            return MP_TRACE_IO;
    }
    if (fprintf(output, "{\"count\":%zu,\"dropped\":%" PRIu64 "}\n",
                trace->count, trace->dropped) < 0)
        return MP_TRACE_IO;
    return fflush(output) == 0 && !ferror(output) ? MP_TRACE_OK : MP_TRACE_IO;
}
