#ifndef CAAFS_TAIL_LATENCY_TRACE_H
#define CAAFS_TAIL_LATENCY_TRACE_H

/*
 * 선택적 꼬리 지연 계측 공용 계약.
 *
 * CAAFS_TAIL_LATENCY_TRACE=1 및 CAAFS_TAIL_LATENCY_TRACE_DIR가 모두 있을
 * 때만 파일 I/O와 별도 공유 메모리를 사용한다. Context 구조체를 바꾸지 않고
 * 기존 semaphore 안에서 TailTraceState를 함께 갱신해 FUSE와 연결한다.
 */

#include <stdint.h>

#include "caafs_struct.h"

#define TAIL_TRACE_SHM_NAME "/caafs_tail_latency_trace"
#define TAIL_TRACE_MAGIC UINT64_C(0x4341414653545243) /* "CAAFSTRC" */
#define TAIL_TRACE_VERSION 1U

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t size;
    uint64_t generation;
    uint64_t event_id;
    /* 공식 성능 실행이 부여하는 반복 번호. 운영 detector/aggregator에서는 0이다. */
    uint64_t iteration;
    uint64_t detector_event_monotonic_ns;
    uint64_t detector_dgram_monotonic_ns;
    uint64_t aggregator_receive_monotonic_ns;
    uint64_t shm_write_start_monotonic_ns;
    uint64_t shm_write_end_monotonic_ns;
    uint32_t detector_type;
    uint32_t reserved;
} TailTraceState;

int tail_trace_enabled(void);
uint64_t tail_trace_monotonic_ns(void);
uint64_t tail_trace_next_event_id(void);

/* component별 CSV는 PID를 파일명에 넣어 다중 프로세스 append 경합을 피한다. */
int tail_trace_init(const char *component);
void tail_trace_close(void);

/* detector가 OS/poll 결과를 읽은 뒤 DGRAM을 만들 때 호출한다. */
void tail_trace_prepare_dgram(DGRAM_Event *event, uint64_t observed_monotonic_ns);

/* aggregator(writer)와 FUSE(reader)가 선택적으로 붙는 메타데이터 shm이다. */
int tail_trace_open_shared_writer(void);
int tail_trace_attach_shared_reader(void);
void tail_trace_close_shared(void);
void tail_trace_unlink_shared(void);
int tail_trace_publish_shared(const TailTraceState *state);
int tail_trace_snapshot_shared(TailTraceState *state);

/* path는 CSV에 원문 대신 안정적인 FNV-1a 식별자로만 기록한다. */
void tail_trace_emit(const char *event_type,
                     const TailTraceState *state,
                     const char *path,
                     int policy_status,
                     const char *result,
                     int error_number,
                     const char *detail);
void tail_trace_emit_at(const char *event_type,
                        const TailTraceState *state,
                        const char *path,
                        int policy_status,
                        const char *result,
                        int error_number,
                        const char *detail,
                        uint64_t monotonic_ns);

#endif /* CAAFS_TAIL_LATENCY_TRACE_H */
