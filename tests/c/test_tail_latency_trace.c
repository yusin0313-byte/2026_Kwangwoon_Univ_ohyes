/*
 * QA-LEVEL: L0
 * QA-WHAT: 선택적 tail trace의 기본 비활성화와 event_id→shared generation 연결을 검증한다.
 * QA-NEEDS: Linux POSIX shared memory.
 * QA-RUN: make -C tests/c test_tail_latency_trace && ./tests/c/test_tail_latency_trace enabled
 */

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tail_latency_trace.h"

static void test_disabled(void)
{
    unsetenv("CAAFS_TAIL_LATENCY_TRACE");
    unsetenv("CAAFS_TAIL_LATENCY_TRACE_DIR");
    assert(!tail_trace_enabled());
    assert(tail_trace_init("unit") == 0);
}

static void test_enabled(void)
{
    char directory[] = "/tmp/caafs_tail_trace_test_XXXXXX";
    assert(mkdtemp(directory) != NULL);
    assert(setenv("CAAFS_TAIL_LATENCY_TRACE", "1", 1) == 0);
    assert(setenv("CAAFS_TAIL_LATENCY_TRACE_DIR", directory, 1) == 0);
    assert(setenv("CAAFS_TAIL_LATENCY_RUN_ID", "unit", 1) == 0);

    assert(tail_trace_enabled());
    assert(tail_trace_init("unit") == 0);

    DGRAM_Event event;
    memset(&event, 0, sizeof(event));
    event.type = WIFI;
    tail_trace_prepare_dgram(&event, tail_trace_monotonic_ns());
    assert(event.event_id != 0);
    assert(event.detector_event_monotonic_ns != 0);
    assert(event.detector_dgram_monotonic_ns >= event.detector_event_monotonic_ns);

    assert(tail_trace_open_shared_writer() == 0);
    TailTraceState written = {0};
    written.generation = 7;
    written.event_id = event.event_id;
    written.detector_type = (uint32_t)event.type;
    assert(tail_trace_publish_shared(&written) == 0);

    TailTraceState observed = {0};
    assert(tail_trace_snapshot_shared(&observed) == 0);
    assert(observed.generation == 7);
    assert(observed.event_id == event.event_id);

    tail_trace_close();
    tail_trace_unlink_shared();

    DIR *dir = opendir(directory);
    assert(dir != NULL);
    struct dirent *entry;
    int csv_found = 0;
    while ((entry = readdir(dir)) != NULL) {
        if (strstr(entry->d_name, "tail_latency_trace.unit.") == entry->d_name) {
            csv_found = 1;
            char path[512];
            snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
            unlink(path);
        }
    }
    closedir(dir);
    assert(csv_found);
    assert(rmdir(directory) == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (strcmp(argv[1], "disabled") == 0) {
        test_disabled();
    } else if (strcmp(argv[1], "enabled") == 0) {
        test_enabled();
    } else {
        assert(!"unknown test mode");
    }
    return 0;
}
