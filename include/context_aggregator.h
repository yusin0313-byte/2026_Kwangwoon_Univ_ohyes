#ifndef CONTEXT_MONITOR_H
#define CONTEXT_MONITOR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(자르기), snprintf(스트링 만들기)*/
#include <errno.h>

/*opendir, readdir, closedir to read the list from the policy path*/
#include <dirent.h>

/*감지기에서 오는 값 확인*/
#include <sys/epoll.h>

/*================================= values settings ==================================*/
#define POLICY_PATH "/home/user/CAAFS/json_folder" /*임시 value*/
#define MAX_POLICIES 64 /*임시 value*/
#define MAX_POLICY_LENGTH 512 /*임시 value*/
#define MAX_PATH_LENGTH 256 /*임시 value*/

#define EPOLL_SIZE 50 /*임시 value*/

/*================================= structure settings ==================================*/














#endif // CONTEXT_MONITOR_H