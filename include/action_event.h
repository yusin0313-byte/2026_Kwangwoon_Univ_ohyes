// action_event.h
#ifndef ACTION_EVENT_H
#define ACTION_EVENT_H

#include <limits.h>

#define ACTION_SOCKET_NAME "caafs_action.sock"
#define ACTION_REASON_LEN 64
#define ACTION_TEXT_LEN 256
#define ACTION_PROG_LEN 256

typedef enum {
    ACT_NONE = 0,
    ACT_NOTIFY = 1,
    ACT_WARN = 2,
    ACT_EXEC = 3
} ActionType;

typedef struct {
    ActionType action;
    char path[PATH_MAX];
    char reason[ACTION_REASON_LEN];
    char title[ACTION_TEXT_LEN];
    char message[ACTION_TEXT_LEN];
    char program[ACTION_PROG_LEN];
} ActionEvent;

#endif