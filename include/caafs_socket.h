#ifndef SOCKET_H
#define SOCKET_H

/*소켓용*/
#include <sys/socket.h> /*소켓 통신*/
#include <sys/un.h> /*Unix Domain socket(host 내부 프로세스 간 통신용) 주소 구조체 정의용*/
#include <unistd.h> /*fd 해제, 소켓 파일 삭제 close,unlink*/

#include <libgen.h> /*path 조작이 쉬움, dirname*/
#include <sys/stat.h> /*mkdir */


/*======================== value settings ========================*/
#define AGGREGATOR_SOCKET "/tmp/aggregator_sock.sock" /*.sock 는 없어도 됨*/
#define EXT_SOCK_PATH "/tmp/caafs_ext_sock"


#define TARGET_ID "AB:AB:CD:CD:E0:E0" /*찾으려는 장치의 id*/

#define BT_LIST_MAX 10 /*임시, 최대 10개의 MAC 주소 저장하게끔. */

#endif/*SOCKET_H*/