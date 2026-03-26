#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(자르기), snprintf(스트링 만들기)*/
#include <errno.h>

#include <ctype.h> /* isalpha (ANSI제거용)*/

/*소켓용*/
#include <sys/socket.h> /*소켓 통신*/
#include <sys/un.h> /*Unix Domain socket(host 내부 프로세스 간 통신용) 주소 구조체 정의용*/
#include <unistd.h> /*fd 해제, 소켓 파일 삭제 close,unlink*/

#include <libgen.h> /*path 조작이 쉬움, dirname*/
#include <sys/stat.h> /*mkdir */

#define EXAMPLE_SOCK_NAME "example_sock.sock" /*.sock 는 없어도 됨*/

#define TARGET_ID "AB:AB:CD:CD:E0:E0" /*찾으려는 장치의 id*/


int main()
{
    char* cwd = getcwd(NULL,0); /*동적 할당: 현재 작업 경로 얻기*/
    fprintf(stdout,"CWD: %s\n",cwd);
    if(cwd == NULL) { fprintf(stderr,"[MAIN] getcwd failed.\n"); return 1;}

    /* 경로 생성*/
    char* sock_path = strdup(cwd);
    dirname(sock_path);
    strcat(sock_path,"/sock");
    strcat(sock_path,"/");
    strcat(sock_path,EXAMPLE_SOCK_NAME);

    fprintf(stdout,"sock_path: %s\n",sock_path);
    /*소켓 만들기*/
    /*fd 생성*/
    int example_socket = socket(AF_UNIX,SOCK_DGRAM,0); 
    
    /*목적지 설정*/
    struct sockaddr_un addr;
    addr.sun_family = AF_UNIX; /*Unix domain socket임을 명시*/
    
    strcpy(addr.sun_path,sock_path); /*set socket path*/
    free(sock_path);

    /*전송 메세지 작성 및 전송*/
    char msg[256] = {'\0',};
    strcpy(msg,"message from bt_detector");
    // sendto(example_socket,&msg,sizeof(msg),0,(struct sockaddr*)&addr,sizeof(addr));

    free(cwd);

    FILE* fp_bt = popen("bluetoothctl -- scan on","r");

    if(fp_bt == NULL) {fprintf(stderr,"popen bluetoothctl failed.\n"); return 1;}

    char buffer[256] = {'\0',};
    while(fgets(buffer,sizeof(buffer),fp_bt))
    {
        /*ANSI 로 색 넣어서 출력함. 일반 문자열로는 안됨*/
        if(strstr(buffer,"NEW")|| strstr(buffer,"DEL"))
        {
            fprintf(stdout,"fgets:: %s\n",buffer);
            fflush(stdout);
        }
        /*블루투스 비콘 찾으면 전달*/
        if(strstr(buffer,TARGET_ID))
        {
            strcpy(msg,buffer);
            sendto(example_socket,&msg,sizeof(msg),0,(struct sockaddr*)&addr,sizeof(addr));
        }

    }

    return 0;

}
