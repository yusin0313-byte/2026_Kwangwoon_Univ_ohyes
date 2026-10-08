#ifndef CAAFS_POLICY_EVAL_H
#define CAAFS_POLICY_EVAL_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "caafs_struct.h"

/* 정책이 참조하는 문맥의 갱신이 임계를 넘겼을 때 붙는 액션 문자열.
   팝업 메시지의 액션 칸(DGRAM_External.ops)이 20바이트라 그보다 짧아야 한다. */
#define POLICY_ACTION_CONTEXT_TIMEOUT "CONTEXT_TIMEOUT"

enum PolicyStatus {
    POLICY_ALLOW = 0,
    POLICY_HIDE = 1,
    POLICY_DENY = 2,
    POLICY_READ_ONLY = 3,
    POLICY_DENY_HIDE = 4,
    POLICY_SHOW = 5,
    POLICY_AUTO_RUN = 6
};

#define POLICY_SERIALIZED_LINE_MAX 4096
#define POLICY_SERIALIZED_PARTS_MAX 12

/* A policy line split once into immutable fields.  Offsets, rather than
 * pointers, make the value safe to move into a bounded cache. */
typedef struct {
    char storage[POLICY_SERIALIZED_LINE_MAX];
    uint16_t part_offsets[POLICY_SERIALIZED_PARTS_MAX];
    uint8_t part_count;
} ParsedPolicyLine;

/* Parse the static representation of one serialized policy line. */
int policy_parse_line(const char *policy_line, ParsedPolicyLine *parsed);

/* Re-evaluate a parsed line against dynamic time/context state. */
int policy_eval_parsed_line(const ParsedPolicyLine *parsed, int current_minute,
                            const Context *context, char *out_action,
                            size_t out_action_size);

/* Minute-accurate parsed-policy variant used by the FUSE cache. */
int policy_eval_parsed_line_at(const ParsedPolicyLine *parsed, int current_hour,
                               int current_minute, int iso_weekday,
                               const Context *context, char *out_action,
                               size_t out_action_size);

/* 문맥 축별 "낡음"(갱신시간 초과) 비트.
 * 판정(policy_eval_line_at)은 그 정책이 참조하는 축만 보지만, 이 마스크는
 * 정책과 무관하게 7축을 모두 계산한다 — 호출자가 "신선도 상태가 바뀌었나"만
 * 알면 되는 경우(FUSE 데몬의 read 판정 캐시 무효화)를 위한 것이다. */
#define CTX_STALE_WIFI           (1u << 0)
#define CTX_STALE_BT             (1u << 1)
#define CTX_STALE_PROCESS        (1u << 2)
#define CTX_STALE_DEVICE         (1u << 3)
#define CTX_STALE_GATEWAY        (1u << 4)
#define CTX_STALE_CONNECTED_WIFI (1u << 5)
#define CTX_STALE_CONNECTED_BT   (1u << 6)
#define CTX_STALE_ALL            0x7Fu

/* 각 축의 *_updated_at 을 now 와 비교해 낡은 축의 비트를 세운 값을 돌려준다.
 * 임계는 판정이 쓰는 것과 같다(policy_eval.c). 갱신시각이 0(감지기가 한 번도
 * 안 뜸)이거나 미래인 것, now 를 못 읽은 것도 낡음으로 친다(fail-close).
 * context 가 NULL 이면 CTX_STALE_ALL 이다. */
unsigned int policy_context_stale_mask(const Context *context, time_t now);

/* 방 조건(network 칸의 room: 토큰) 판정 함수. 1 = 그 방 안, 0 = 밖.
 * 3상태(사이 구간에서 직전 유지)는 상태가 필요해 FUSE 데몬이 자기 함수를 등록한다
 * (fuse_passthrough.c 의 daemon_room_judge). 등록이 없으면(테스트 등) 상태 없이
 * "지금 스캔 한 번의 거리 ≤ T_in" 으로 판정한다. 토큰 형식은 include/room_match.h. */
typedef int (*policy_room_judge_fn)(const char *room_token, const Context *context);
void policy_set_room_judge(policy_room_judge_fn judge);

/* Evaluate one serialized policy line against a context snapshot.
 * current_minute 은 하루 기준 분(0~1439) 이다 — 시(hour)가 아니다.
 * 정책의 시간 값은 legacy "H" 또는 새 "HH:MM" 형식이다.
 * A NULL context is valid: policies containing only time/action fields can
 * still match, while an explicit context condition cannot. */
int policy_eval_line(const char *policy_line, int current_minute,
                     const Context *context, char *out_action,
                     size_t out_action_size);

/* Minute-accurate variant used by the FUSE daemon. iso_weekday follows
 * ISO-8601 (Monday=1 ... Sunday=7). */
int policy_eval_line_at(const char *policy_line, int current_hour,
                        int current_minute, int iso_weekday,
                        const Context *context, char *out_action,
                        size_t out_action_size);

#endif
