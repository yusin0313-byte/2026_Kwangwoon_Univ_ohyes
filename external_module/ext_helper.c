#include <stdio.h>
#include "caafs_socket.h"
#include "caafs_struct.h"
#include <sys/epoll.h>
#include <stdlib.h>
#include <string.h> /*strrchr(자르기), snprintf(스트링 만들기)*/
#include <errno.h>



/*=================================== MAIN ======================================*/
int main()
{
    /*=================================== 소켓 생성 ======================================*/
    int sockfd = socket(AF_UNIX,SOCK_DGRAM,0);

    struct sockaddr_un addr;
    addr.sun_family = AF_UNIX; /*Unix domain socket임을 명시*/
    
    strcpy(addr.sun_path,EXT_SOCK_PATH); /*set socket path*/

    unlink(EXT_SOCK_PATH); /*있다면 지우고 새로*/

        /*binding*/
    if (bind(sockfd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        fprintf(stderr, "[EXT_HELPER] bind failed: %s\n", strerror(errno));
        close(sockfd);
        return 1;
    }


    /* =============================== epoll ===================================*/
    int fd_epoll = epoll_create(1024);
    if(fd_epoll== -1){ printf("[EXT_HELPER] epoll creation Failed.\n"); return 1;}

    /*========== 감시 할 이벤트 설정 ==========*/
    struct epoll_event event[10]; 
    event[0].events = EPOLLIN;
    event[0].data.fd = sockfd;
    /* ========== 이벤트 등록 ========== */
    epoll_ctl(fd_epoll,EPOLL_CTL_ADD,sockfd,&event[0]); 


    struct epoll_event events[10]; /*발생한 이벤트들을 담을 대기열, 데이터는 없고 알리기만 함*/

    /* ========== 계속 돌면서 감지기에서 이벤트 오기를 대기 ========== */
    while(1)
    {
        /*이벤트 처리하는 동안 온 이벤트는 최대 10개 담을 수 있음, 즉각 반응*/
        int event_cnt = 0; /* 그동안 온 이벤트 수*/

        /*==================== 이벤트 대기 ====================*/
        event_cnt = epoll_wait(fd_epoll, events, 10, -1); /*-1 == 무한대기*/
        if(event_cnt == -1) { fprintf(stderr,"[EPOLL] epoll_wait failed.\n"); return 1;}
    
        /*==================== 이벤트 처리 ====================*/
        for (size_t i = 0; i < event_cnt; i++)
        {
            /*이벤트 구분*/
            
            if(events[i].data.fd == sockfd)/*특정 소켓에서 온 이벤트라면*/
            {
                /*데이터 받는 변수*/
                DGRAM_External recv_data;
                /*epoll은 알려주기만 하고 실제 데이터는 받아와야함.*/
                recvfrom(sockfd, &recv_data, sizeof(DGRAM_External), 0, NULL, NULL);
                printf("[EXT_HELPER] Opcode: %s, Target Path: %s \n",recv_data.ops,recv_data.target_path);
            }
            else/*그 외에서 온 입력이라면*/
            {
                fprintf(stderr,"[EXT][EPOLL] unidentified data.\n");
            }
        }
    
    }   
    close(sockfd);
    return 0;
}