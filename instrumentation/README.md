# Host trace recorder

Link `mp_trace.c` and include `mp_trace.h` in the C11 harness.
Use one recorder per single-threaded test run; synchronize externally if sharing.
The scheduler supplies the event order; no clock or host identifiers are recorded.

```c
mp_trace_t trace = {0};
mp_trace_record(&trace, MP_TRACE_START, 1, 0);
mp_trace_record(&trace, MP_TRACE_SEND, 1, 4);
mp_trace_status_t result = mp_trace_export_jsonl(&trace, stdout);
```

```jsonl
{"seq":0,"event":"start","task":1,"value":0}
{"seq":1,"event":"send","task":1,"value":4}
{"count":2,"dropped":0}
```

The task ID and value are unsigned 32-bit integers. Use the value for a test
counter, message length or status code, never message contents or pointers.
The first 256 events are retained. Later valid events return `MP_TRACE_FULL`
and increment the saturating 64-bit drop counter. Invalid events return
`MP_TRACE_INVALID` without changing either counter. Exports are non-destructive:
a summary always follows the events, even in an empty trace. The caller owns
the writable byte stream; `MP_TRACE_IO` indicates a possibly partial write.
Call `mp_trace_reset(&trace)` to begin another run.

Run `sh instrumentation/test.sh` from the repository root.
