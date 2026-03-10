#ifndef CONTEXT_MONITOR_H
#define CONTEXT_MONITOR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*opendir, readdir, closedir to read the list from the policy path*/
#include <dirent.h>
#include <cJSON.h>


/*about the trigger*/
typedef struct
{
    char time[10];/*00:00~23:59*/
    char days[7][4]; /*["MON", "TUE", "WED",]*/
    char date[11]; /*2026-04-11*/

    char prog[100]; /*path?*/

    // char wifi_ssid[64];
    char bt_device[64]; /*blue tooth dev*/

}Rule;


typedef struct
{
    char type[10];
    char target[256];

}Action;

typedef struct
{
    char policy_id[100];
    char target_path[256];
    char target_type[10];
    Action action;
    Rule rule;
    
}policy;

/*===외부에서 사용 할 함수들이 있다면 밑에 작성===*/













#endif // CONTEXT_MONITOR_H