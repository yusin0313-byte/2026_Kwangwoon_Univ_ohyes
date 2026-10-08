#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L

#include "tail_latency_trace.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

/* 기본 경로에서는 getenv 한 번 뒤 즉시 반환해 정책 처리나 기존 로그에 관여하지 않는다. */
static int trace_enabled_cache = -1;
static FILE *trace_file = NULL;
static TailTraceState *shared_state = NULL;
static int shared_fd = -1;
static uint64_t local_event_sequence = 0;
static char trace_run_id[96] = "";

static int env_is_enabled(const char *value)
{
    return value != NULL &&
           (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "TRUE") == 0);
}

int tail_trace_enabled(void)
{
    if (trace_enabled_cache < 0) {
        const char *directory = getenv("CAAFS_TAIL_LATENCY_TRACE_DIR");

        trace_enabled_cache =
            env_is_enabled(getenv("CAAFS_TAIL_LATENCY_TRACE")) &&
            directory != NULL && directory[0] != '\0';
    }

    return trace_enabled_cache;
}

uint64_t tail_trace_monotonic_ns(void)
{
    struct timespec now;

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }

    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

uint64_t tail_trace_next_event_id(void)
{
    /* PID 상위 32비트 + 프로세스 내부 sequence 하위 32비트: run_id와 함께 유일하다. */
    local_event_sequence++;
    return ((uint64_t)(uint32_t)getpid() << 32) |
           (local_event_sequence & UINT64_C(0xffffffff));
}

static long trace_thread_id(void)
{
    return (long)syscall(SYS_gettid);
}

static uint64_t path_identifier(const char *path)
{
    /* 원문 경로를 CSV에 남기지 않는 64-bit FNV-1a. 보안 해시가 아니라 식별자다. */
    uint64_t hash = UINT64_C(1469598103934665603);

    if (path == NULL) {
        return 0;
    }

    for (const unsigned char *cursor = (const unsigned char *)path;
         *cursor != '\0';
         cursor++) {
        hash ^= *cursor;
        hash *= UINT64_C(1099511628211);
    }

    return hash;
}

static void csv_string(FILE *file, const char *value)
{
    fputc('"', file);
    if (value != NULL) {
        for (const char *cursor = value; *cursor != '\0'; cursor++) {
            if (*cursor == '"') {
                fputc('"', file);
            }
            fputc(*cursor == '\n' || *cursor == '\r' ? ' ' : *cursor, file);
        }
    }
    fputc('"', file);
}

int tail_trace_init(const char *component)
{
    if (!tail_trace_enabled()) {
        return 0;
    }

    if (trace_file != NULL) {
        return 0;
    }

    const char *directory = getenv("CAAFS_TAIL_LATENCY_TRACE_DIR");
    const char *run_id = getenv("CAAFS_TAIL_LATENCY_RUN_ID");
    char path[4096];
    struct stat metadata;

    if (directory == NULL || component == NULL ||
        snprintf(path, sizeof(path), "%s/tail_latency_trace.%s.%ld.csv",
                 directory, component, (long)getpid()) >= (int)sizeof(path)) {
        fprintf(stderr, "[tail-trace] trace CSV 경로를 만들 수 없습니다.\n");
        return -1;
    }

    if (run_id != NULL) {
        snprintf(trace_run_id, sizeof(trace_run_id), "%s", run_id);
    } else {
        snprintf(trace_run_id, sizeof(trace_run_id), "manual-%ld", (long)getpid());
    }

    trace_file = fopen(path, "a");
    if (trace_file == NULL) {
        fprintf(stderr, "[tail-trace] trace CSV를 열 수 없습니다: %s: %s\n",
                path, strerror(errno));
        return -1;
    }

    if (fstat(fileno(trace_file), &metadata) == 0 && metadata.st_size == 0) {
        fputs("event_type,event_id,run_id,iteration,monotonic_ns,process_id,thread_id,"
              "path_id,context_generation,policy_status,result,errno,detail\n",
              trace_file);
    }

    /* trace 중에도 호출별 fsync는 하지 않는다. 계측 자체가 지연을 만들 수 있다. */
    setvbuf(trace_file, NULL, _IOFBF, 64 * 1024);
    return 0;
}

void tail_trace_emit_at(const char *event_type,
                        const TailTraceState *state,
                        const char *path,
                        int policy_status,
                        const char *result,
                        int error_number,
                        const char *detail,
                        uint64_t monotonic_ns)
{
    if (!tail_trace_enabled() || trace_file == NULL || event_type == NULL) {
        return;
    }

    fprintf(trace_file, "%s,%llu,", event_type,
            (unsigned long long)(state == NULL ? 0 : state->event_id));
    csv_string(trace_file, trace_run_id);
    fprintf(trace_file, ",%llu,%llu,%ld,%ld,%016llx,%llu,%d,",
            (unsigned long long)(state == NULL ? 0 : state->iteration),
            (unsigned long long)monotonic_ns,
            (long)getpid(), trace_thread_id(),
            (unsigned long long)path_identifier(path),
            (unsigned long long)(state == NULL ? 0 : state->generation),
            policy_status);
    csv_string(trace_file, result == NULL ? "" : result);
    fprintf(trace_file, ",%d,", error_number);
    csv_string(trace_file, detail == NULL ? "" : detail);
    fputc('\n', trace_file);
}

void tail_trace_emit(const char *event_type,
                     const TailTraceState *state,
                     const char *path,
                     int policy_status,
                     const char *result,
                     int error_number,
                     const char *detail)
{
    tail_trace_emit_at(event_type, state, path, policy_status, result,
                       error_number, detail, tail_trace_monotonic_ns());
}

void tail_trace_prepare_dgram(DGRAM_Event *event, uint64_t observed_monotonic_ns)
{
    if (!tail_trace_enabled() || event == NULL) {
        return;
    }

    event->event_id = tail_trace_next_event_id();
    event->detector_event_monotonic_ns = observed_monotonic_ns != 0
        ? observed_monotonic_ns : tail_trace_monotonic_ns();
    event->detector_dgram_monotonic_ns = tail_trace_monotonic_ns();

    TailTraceState state;
    memset(&state, 0, sizeof(state));
    state.event_id = event->event_id;
    state.detector_event_monotonic_ns = event->detector_event_monotonic_ns;
    state.detector_dgram_monotonic_ns = event->detector_dgram_monotonic_ns;
    state.detector_type = (uint32_t)event->type;
    tail_trace_emit("detector_dgram_created", &state, NULL, -1, "created", 0, "");
}

static int map_shared(int flags, int writable)
{
    shared_fd = shm_open(TAIL_TRACE_SHM_NAME, flags, 0600);
    if (shared_fd < 0) {
        return -1;
    }

    shared_state = mmap(NULL, sizeof(*shared_state),
                        writable ? PROT_READ | PROT_WRITE : PROT_READ,
                        MAP_SHARED, shared_fd, 0);
    if (shared_state == MAP_FAILED) {
        shared_state = NULL;
        close(shared_fd);
        shared_fd = -1;
        return -1;
    }

    return 0;
}

int tail_trace_open_shared_writer(void)
{
    if (!tail_trace_enabled()) {
        return 0;
    }
    if (shared_state != NULL) {
        return 0;
    }

    shared_fd = shm_open(TAIL_TRACE_SHM_NAME, O_CREAT | O_RDWR, 0600);
    if (shared_fd < 0) {
        return -1;
    }
    if (ftruncate(shared_fd, (off_t)sizeof(*shared_state)) != 0) {
        close(shared_fd);
        shared_fd = -1;
        return -1;
    }

    shared_state = mmap(NULL, sizeof(*shared_state), PROT_READ | PROT_WRITE,
                        MAP_SHARED, shared_fd, 0);
    if (shared_state == MAP_FAILED) {
        shared_state = NULL;
        close(shared_fd);
        shared_fd = -1;
        return -1;
    }

    memset(shared_state, 0, sizeof(*shared_state));
    shared_state->magic = TAIL_TRACE_MAGIC;
    shared_state->version = TAIL_TRACE_VERSION;
    shared_state->size = (uint32_t)sizeof(*shared_state);
    return 0;
}

int tail_trace_attach_shared_reader(void)
{
    if (!tail_trace_enabled()) {
        return 0;
    }
    if (shared_state != NULL) {
        return 0;
    }
    return map_shared(O_RDONLY, 0);
}

void tail_trace_close_shared(void)
{
    if (shared_state != NULL) {
        munmap(shared_state, sizeof(*shared_state));
        shared_state = NULL;
    }
    if (shared_fd >= 0) {
        close(shared_fd);
        shared_fd = -1;
    }
}

void tail_trace_unlink_shared(void)
{
    if (tail_trace_enabled()) {
        shm_unlink(TAIL_TRACE_SHM_NAME);
    }
}

int tail_trace_publish_shared(const TailTraceState *state)
{
    if (!tail_trace_enabled()) {
        return 0;
    }
    if (shared_state == NULL || state == NULL) {
        return -1;
    }

    *shared_state = *state;
    shared_state->magic = TAIL_TRACE_MAGIC;
    shared_state->version = TAIL_TRACE_VERSION;
    shared_state->size = (uint32_t)sizeof(*shared_state);
    return 0;
}

int tail_trace_snapshot_shared(TailTraceState *state)
{
    if (!tail_trace_enabled()) {
        return 0;
    }
    if (shared_state == NULL || state == NULL ||
        shared_state->magic != TAIL_TRACE_MAGIC ||
        shared_state->version != TAIL_TRACE_VERSION ||
        shared_state->size != sizeof(*shared_state)) {
        return -1;
    }

    *state = *shared_state;
    return 0;
}

void tail_trace_close(void)
{
    if (trace_file != NULL) {
        fclose(trace_file);
        trace_file = NULL;
    }
    tail_trace_close_shared();
}
