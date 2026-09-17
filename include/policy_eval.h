#ifndef CAAFS_POLICY_EVAL_H
#define CAAFS_POLICY_EVAL_H

#include <stddef.h>

#include "caafs_struct.h"

#define POLICY_ACTION_CONTEXT_TIMEOUT "CONTEXT_TIMEOUT_DENY"

enum PolicyStatus {
    POLICY_ALLOW = 0,
    POLICY_HIDE = 1,
    POLICY_DENY = 2,
    POLICY_READ_ONLY = 3,
    POLICY_DENY_HIDE = 4,
    POLICY_SHOW = 5,
    POLICY_AUTO_RUN = 6
};

/* Evaluate one serialized policy line against a context snapshot.
 * current_minute 은 하루 기준 분(0~1439) 이다 — 시(hour)가 아니다.
 * 정책의 시간 값은 "H" 또는 "H:M" 이며, 분을 안 적으면 00분이다.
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
