#define _DEFAULT_SOURCE /*DT_REG를 감싼 dirent.h의 __USE_MISC 매크로를 활성화:gemini*/
#include "context_aggregator.h"
#include "shm_context.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

#include <errno.h>

/*=== 화면 줄 배치 (섹션별 시작줄) ===*/
#define LINE_TIME     0                       // 시각
#define LINE_CONN_WIFI 2
#define LINE_GATEWAY  4                      // 게이트웨이
#define LINE_BT       6                       // 블루투스 (헤더 1줄 + 목록)
#define LINE_WIFI     (LINE_BT + MAX_BT_SHOW + 2)
#define LINE_DEVICE   (LINE_WIFI + WIFI_CONTEXT_NEEDED + 2)
#define LINE_CONN_BT (LINE_DEVICE + MAX_DEV_SHOW + 2)


/*it might be reused when the policies are newly updated.*/
DIR* POLICY_DIR=NULL;

/*init the policy array & read all policies' json from POLICY_PATH*/
int aggregator_init()
{
    return 0;
}

/*=========================== socket dgram =================================*/
/* socket for sending data*/
int aggregator_sock_fd = -1;
struct sockaddr_un addr;
int set_socket_env()
{
    /*소켓은 기존 파일 있으면 안됨, 있다면 지우고 시작*/
    unlink(AGGREGATOR_SOCKET);

    fprintf(stdout,"Aggregator's set_socket()\n");

    /* 경로 생성*/
    fprintf(stdout,"Aggregator sock_path: %s\n",AGGREGATOR_SOCKET);

    /*소켓 만들기*/
    /*sock_fd setting*/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0); 
    
    /*목적지 설정*/
    addr.sun_family = AF_UNIX; /*Unix domain socket임을 명시*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;
}

/*=========================== shared mem =================================*/
// static Rule* shm_context;
// static BTDevice* shm_context_bt;
static sem_t* shm_sema;
static Context* curr_context;


void shm_init()
{
    /*================ shared mem ===============*/
    fprintf(stdout,"shm settings.\n");
    int fd_shm = shm_open(SHM_NAME,O_CREAT | O_RDWR, 0600);

    size_t shm_size = sizeof(Context);
    /*memory 공간 확보*/
    ftruncate(fd_shm,shm_size);

    /*공유 메모리를 이 프로세스 주소공간에 매핑, 변경 사항이 다른 프로세스에도 즉시 반영*/
    curr_context = mmap(NULL,shm_size,PROT_READ|PROT_WRITE, MAP_SHARED,fd_shm,0);
    memset(curr_context,0,shm_size); /*초기화*/

    /*make semaphore, 1: "unlocked"*/
    shm_sema = sem_open(SEM_NAME,O_CREAT,0600, 1);

    close(fd_shm);
    fprintf(stdout,"shm settings ended.\n");

}

void shm_update_bt(BTDevice* new_context_bt)
{
    /*lock SEMA*/
    sem_wait(shm_sema);
    memcpy(curr_context->bt,new_context_bt,sizeof(BTDevice)*MAX_BT_DEVICE);
    
    /*잘 옮겨졌나 출력 부분*/
    mvprintw(LINE_BT, 0, "--- Bluetooth ---"); clrtoeol();
    
    for (int i = 0; i < MAX_BT_SHOW; i++) 
    {
        if (new_context_bt[i].rssi == 0) break;
        mvprintw(LINE_BT+1+i,0,"MAC: %s, RSSI: %d, last seen: %lld", \
                        curr_context->bt[i].mac,curr_context->bt[i].rssi, curr_context->bt->last_seen);
        
        clrtoeol();
    }
    
    sem_post(shm_sema); /*unlock SEMA*/
    refresh();
}

void shm_update_connected_bt(BTDevice* new_conn)
{
    sem_wait(shm_sema);
    memcpy(curr_context->connected_bt, new_conn, sizeof(BTDevice)*MAX_CONNECTED_BT);

    /* 출력 */
    mvprintw(LINE_CONN_BT, 0, "--- Connected BT ---"); clrtoeol();
    
    int r = 1; //출력 위치용 변수
    for(int i=0;i<MAX_CONNECTED_BT;i++)
    {
        if(curr_context->connected_bt[i].mac[0]=='\0') break;

        mvprintw(LINE_CONN_BT+r, 0, "  %s [%s]",
            curr_context->connected_bt[i].name,
            curr_context->connected_bt[i].mac);
        
        clrtoeol(); r++;
    }
    
    sem_post(shm_sema);
    refresh();
}

void shm_update_wifi(Wifi* new_context_wifi)
{
    /*lock SEMA*/
    sem_wait(shm_sema);
    memcpy(curr_context->Wifis,new_context_wifi,sizeof(Wifi)*WIFI_CONTEXT_NEEDED);
    
   /*잘 옮겨졌나 출력 부분*/
    mvprintw(LINE_WIFI, 0, "--- WiFi ---");

    for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
        if (new_context_wifi[i].signal == 0) break;

        mvprintw(LINE_WIFI+1+i, 0, " MAC: %s ,Signal %d ,SSID %s",
            new_context_wifi[i].bssid, new_context_wifi[i].signal, new_context_wifi[i].ssid);
        
        clrtoeol();
    }
    
    sem_post(shm_sema); /*unlock SEMA*/
    refresh();
}
void shm_update_connected_wifi(Wifi new_context_wifi)
{
    /*lock SEMA*/
    sem_wait(shm_sema);
    memcpy(&(curr_context->connected_Wifi),&new_context_wifi,sizeof(Wifi));
    
    /*잘 옮겨졌나 출력 부분*/
    /*출력*/
    mvprintw(LINE_CONN_WIFI, 0, "--- Connected WiFi ---"); clrtoeol();
    if(curr_context->connected_Wifi.bssid[0] == '\0')
        mvprintw(LINE_CONN_WIFI+1, 0, "  (not connected)");
    else
        mvprintw(LINE_CONN_WIFI+1, 0, "  BSSID: %s, SSID: %s",
            curr_context->connected_Wifi.bssid,
            curr_context->connected_Wifi.ssid);
    clrtoeol();
    
    sem_post(shm_sema); /*unlock SEMA*/
    refresh();
}

void shm_update_gateway(Gateway* GW)
{
    /*lock SEMA*/
    sem_wait(shm_sema);
    memcpy(&curr_context->GW,GW,sizeof(Gateway));
    
   /*잘 옮겨졌나 출력 부분*/
    mvprintw(LINE_GATEWAY,0,"Gateway MAC: %s, subnet: %s, vpn: %d", \
                                    curr_context->GW.gw_mac,curr_context->GW.subnet,curr_context->GW.tun0);
    clrtoeol();

    sem_post(shm_sema); /*unlock SEMA*/
    refresh();
}

void shm_update_device(DeviceTable* devs)
{
    /*lock SEMA*/
    sem_wait(shm_sema);
    memcpy(&curr_context->Devices, devs, sizeof(DeviceTable));

    /*잘 옮겨졌나 출력 부분*/
    mvprintw(LINE_DEVICE, 0, "--- Devices (%d) ---", curr_context->Devices.count);
    clrtoeol();

    for (int i = 0; i < MAX_DEV_SHOW && i < 10; i++) 
    {
        mvprintw(LINE_DEVICE+1+i, 0, "  [%s] %-30s %-12s %s",
            curr_context->Devices.list[i].subsystem,
            curr_context->Devices.list[i].name,
            curr_context->Devices.list[i].model,
            curr_context->Devices.list[i].serial);
        clrtoeol();
    }


    sem_post(shm_sema); /*unlock SEMA*/
    refresh();
}

/*end of the contxt_aggregator*/
void aggregator_destroy()
{
    printf("[AGGREGATOR] Ended.\n");
    return;
};


/*=========================================== main =================================================*/

int main()
{
    setlocale(LC_ALL,""); //한글 출력 용도
    /*===================================== init aggregator ======================================*/
    if(aggregator_init() == 1) return 1;
    
    char* cwd = getcwd(NULL,0); /*동적 할당: 현재 작업 경로 얻기*/
    fprintf(stdout,"CWD: %s\n",cwd);
    if(cwd == NULL) { fprintf(stderr,"[MAIN] getcwd failed.\n"); return 1;}
    free(cwd);

    /*================================ unix socket communication ==============================*/
    /*========== 소켓용 환경 만들기 ==========*/
    if(set_socket_env() != 0)
    { fprintf(stderr,"[MAIN] set_socket_env failed.\n"); return 1;}

    bind(aggregator_sock_fd,(struct sockaddr*)&addr,sizeof(addr));

    /*================================ shared mem ===============================*/
    shm_init();
    
    /* =============================== epoll ===================================*/
    int fd_epoll = epoll_create(1024);
    if(fd_epoll== -1){ printf("[MAIN] epoll creation Failed.\n"); return 1;}


    /*========== 감시 할 이벤트 설정 ==========*/
    struct epoll_event register_events[10]; 
    register_events[0].events = EPOLLIN;
    register_events[0].data.fd = aggregator_sock_fd;
    /* ========== 이벤트 등록 ========== */
    epoll_ctl(fd_epoll,EPOLL_CTL_ADD,aggregator_sock_fd,&register_events[0]); 



    struct epoll_event events[10]; /*발생한 이벤트들을 담을 대기열, 데이터는 없고 알리기만 함*/

    initscr(); /*모니터링 화면 시작*/
    int ticks = 0;
    /* ========== 계속 돌면서 감지기에서 이벤트 오기를 대기 ========== */
    while(1)
    {
        /*이벤트 처리하는 동안 온 이벤트는 최대 10개 담을 수 있음, 즉각 반응*/
        int event_cnt = 0; /* 그동안 온 이벤트 수*/
        if(ticks %5 == 0)
        {
            time_t now = time(NULL);
            struct tm *t = localtime(&now);
            mvprintw(0, 0, "%04d-%02d-%02d %02d:%02d:%02d", \
                    t->tm_year+1900, t->tm_mon+1, t->tm_mday, \
                    t->tm_hour, t->tm_min, t->tm_sec);
            if(ticks >2000000000) ticks=0;        
        }
        refresh();
        /*==================== 이벤트 대기 ====================*/
        event_cnt = epoll_wait(fd_epoll, events, 10, -1); /*-1 == 무한대기*/
        if(event_cnt == -1) 
        {
            if(errno == EINTR) continue;   // 시그널 인터럽트는 정상 → 다시 대기
            fprintf(stderr,"[EPOLL] epoll_wait failed: %s\n", strerror(errno));
            return 1;
        }
    
        /*==================== 이벤트 처리 ====================*/
        for (size_t i = 0; i < event_cnt; i++)
        {
            /*이벤트 구분*/
            
            if(events[i].data.fd == aggregator_sock_fd)/*특정 소켓에서 온 이벤트라면*/
            {
                /*이벤트별 처리*/
                
                /*데이터 받는 변수*/
                DGRAM_Event recv_data;
                /*epoll은 알려주기만 하고 실제 데이터는 받아와야함.*/
                recvfrom(aggregator_sock_fd, &recv_data, sizeof(DGRAM_Event), 0, NULL, NULL);

                /*데이터 종류 별 처리*/
                if(recv_data.type == BT)
                {
                    shm_update_bt(recv_data.data.bt);

                }
                else if(recv_data.type == CONNECTED_BT)
                {
                    shm_update_connected_bt(recv_data.data.connected_bt);

                }
                else if(recv_data.type == WIFI)
                {
                    shm_update_wifi(recv_data.data.Wifis);

                }
                else if(recv_data.type == CONNECTED_WIFI)
                {
                    shm_update_connected_wifi(recv_data.data.connected_Wifi);

                }
                else if(recv_data.type == GATEWAY)
                {
                    shm_update_gateway(&recv_data.data.GW);
                }
                else if(recv_data.type == DEVICE)              // 추가
                {
                    shm_update_device(&recv_data.data.Devices);
                }
                else
                {
                    fprintf(stdout,"[EPOLL] unidentified type data.\n");
                }
            }
            else/*그 외에서 온 입력이라면*/
            {
                fprintf(stderr,"[EPOLL] unidentified data.\n");
            }
        }
    
    }   



    endwin(); /*모니터링 화면 종료*/
    close(aggregator_sock_fd);
    aggregator_destroy();
    return 0;

}