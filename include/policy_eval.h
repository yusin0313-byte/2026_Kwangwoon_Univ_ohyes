#ifndef CAAFS_POLICY_EVAL_H
#define CAAFS_POLICY_EVAL_H

#include <stddef.h>
#include <stdint.h>

#include "caafs_struct.h"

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
