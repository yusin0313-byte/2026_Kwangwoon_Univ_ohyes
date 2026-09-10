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
#define POLICY_SERIALIZED_PARTS_MAX 10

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
int policy_eval_parsed_line(const ParsedPolicyLine *parsed, int current_hour,
                            const Context *context, char *out_action,
                            size_t out_action_size);

/* Evaluate one serialized policy line against a context snapshot.
 * A NULL context is valid: policies containing only time/action fields can
 * still match, while an explicit context condition cannot. */
int policy_eval_line(const char *policy_line, int current_hour,
                     const Context *context, char *out_action,
                     size_t out_action_size);

#endif
