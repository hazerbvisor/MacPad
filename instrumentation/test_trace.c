#include "mp_trace.h"

/* Test mutations remain active even under release CFLAGS. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

static void expect_export(const mp_trace_t *trace, const char *expected) {
    FILE *out = tmpfile();
    assert(out);
    assert(mp_trace_export_jsonl(trace, out) == MP_TRACE_OK);
    rewind(out);
    while (*expected) assert(fgetc(out) == (unsigned char)*expected++);
    assert(fgetc(out) == EOF && !ferror(out));
    assert(fclose(out) == 0);
}

static void test_format(void) {
    static const char expected[] =
        "{\"seq\":0,\"event\":\"start\",\"task\":1,\"value\":0}\n"
        "{\"seq\":1,\"event\":\"run\",\"task\":1,\"value\":1}\n"
        "{\"seq\":2,\"event\":\"yield\",\"task\":1,\"value\":2}\n"
        "{\"seq\":3,\"event\":\"send\",\"task\":1,\"value\":3}\n"
        "{\"seq\":4,\"event\":\"receive\",\"task\":1,\"value\":4}\n"
        "{\"seq\":5,\"event\":\"block\",\"task\":1,\"value\":5}\n"
        "{\"seq\":6,\"event\":\"wake\",\"task\":1,\"value\":6}\n"
        "{\"seq\":7,\"event\":\"exit\",\"task\":1,\"value\":7}\n"
        "{\"seq\":8,\"event\":\"fault\",\"task\":4294967295,\"value\":4294967295}\n"
        "{\"count\":9,\"dropped\":0}\n";
    mp_trace_t trace = {0};
    for (unsigned i = 0; i < 8; ++i)
        assert(mp_trace_record(&trace, (mp_trace_event_t)(i + 1), 1, i) == MP_TRACE_OK);
    assert(mp_trace_record(&trace, MP_TRACE_FAULT, UINT32_MAX, UINT32_MAX) == MP_TRACE_OK);
    expect_export(&trace, expected);
    expect_export(&trace, expected);
}

static void test_overflow(void) {
    mp_trace_t trace;
    mp_trace_reset(&trace);
    for (unsigned i = 0; i < MP_TRACE_CAPACITY; ++i)
        assert(mp_trace_record(&trace, MP_TRACE_RUN, 1, i) == MP_TRACE_OK);
    for (unsigned i = 0; i < 3; ++i)
        assert(mp_trace_record(&trace, MP_TRACE_EXIT, 2, 0) == MP_TRACE_FULL);
    assert(mp_trace_record(&trace, (mp_trace_event_t)0, 1, 0) == MP_TRACE_INVALID);
    assert(trace.count == MP_TRACE_CAPACITY && trace.dropped == 3);
    for (size_t i = 0; i < trace.count; ++i)
        assert(trace.entries[i].value == i && trace.entries[i].event == MP_TRACE_RUN);

    FILE *out = tmpfile();
    assert(out && mp_trace_export_jsonl(&trace, out) == MP_TRACE_OK);
    rewind(out);
    char line[128];
    for (size_t i = 0; i <= MP_TRACE_CAPACITY; ++i) assert(fgets(line, sizeof line, out));
    assert(strcmp(line, "{\"count\":256,\"dropped\":3}\n") == 0);
    assert(fclose(out) == 0);

    trace.dropped = UINT64_MAX;
    assert(mp_trace_record(&trace, MP_TRACE_WAKE, 1, 0) == MP_TRACE_FULL);
    assert(trace.dropped == UINT64_MAX);
    mp_trace_reset(&trace);
    assert(!trace.count && !trace.dropped);
    expect_export(&trace, "{\"count\":0,\"dropped\":0}\n");
    assert(mp_trace_record(&trace, MP_TRACE_START, 9, 3) == MP_TRACE_OK);
    assert(trace.count == 1 && trace.entries[0].task == 9);
}

static void test_errors(void) {
    mp_trace_t trace = {0};
    FILE *out = tmpfile();
    assert(out);
    assert(mp_trace_record(NULL, MP_TRACE_RUN, 0, 0) == MP_TRACE_INVALID);
    assert(mp_trace_record(&trace, (mp_trace_event_t)99, 1, 0) == MP_TRACE_INVALID);
    assert(!trace.count && !trace.dropped);
    assert(mp_trace_export_jsonl(&trace, NULL) == MP_TRACE_INVALID);
    assert(mp_trace_export_jsonl(NULL, out) == MP_TRACE_INVALID);
    trace.count = 1; /* Uninitialized event 0 is not a legal event. */
    assert(mp_trace_export_jsonl(&trace, out) == MP_TRACE_INVALID);
    trace.count = MP_TRACE_CAPACITY + 1;
    assert(mp_trace_record(&trace, MP_TRACE_START, 1, 0) == MP_TRACE_INVALID);
    assert(mp_trace_export_jsonl(&trace, out) == MP_TRACE_INVALID);
    assert(ftell(out) == 0);
    assert(fclose(out) == 0);
#ifdef __linux__
    /* Exercise buffered write failure when this optional device is available. */
    FILE *full = fopen("/dev/full", "wb");
    if (full != NULL) {
        mp_trace_reset(&trace);
        assert(mp_trace_record(&trace, MP_TRACE_EXIT, 1, 0) == MP_TRACE_OK);
        assert(mp_trace_export_jsonl(&trace, full) == MP_TRACE_IO);
        assert(trace.count == 1 && trace.dropped == 0);
        (void)fclose(full);
    }
#endif
}

int main(void) {
    test_format();
    test_overflow();
    test_errors();
    puts("trace: stable JSONL, overflow, reset, invalid input passed");
    return 0;
}
