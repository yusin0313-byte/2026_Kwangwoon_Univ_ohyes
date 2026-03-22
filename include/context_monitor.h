#ifndef CONTEXT_MONITOR_H
#define CONTEXT_MONITOR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(자르기), snprintf(스트링 만들기)*/
#include <errno.h>

/*opendir, readdir, closedir to read the list from the policy path*/
#include <dirent.h>
/*json parser (from github)*/
#include "cJSON.h"

/*감지기에서 오는 값 확인*/
#include <sys/epoll.h>

/*소켓용*/
#include <sys/socket.h> /*소켓 통신*/
#include <sys/un.h> /*Unix Domain socket(host 내부 프로세스 간 통신용) 주소 구조체 정의용*/
#include <unistd.h> /*fd 해제, 소켓 파일 삭제 close,unlink*/

#include <libgen.h> /*path 조작이 쉬움, dirname*/
#include <sys/stat.h> /*mkdir */


/*================================= values settings ==================================*/
#define POLICY_PATH "/home/user/CAAFS/json_folder" /*임시 value*/
#define MAX_POLICIES 64 /*임시 value*/
#define MAX_POLICY_LENGTH 512 /*임시 value*/
#define MAX_PATH_LENGTH 256 /*임시 value*/

#define EPOLL_SIZE 50 /*임시 value*/


/*================================= structure settings ==================================*/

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