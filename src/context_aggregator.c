#define _DEFAULT_SOURCE /*DT_REG를 감싼 dirent.h의 __USE_MISC 매크로를 활성화:gemini*/
#include "context_aggregator.h"
#include "shm_context.h"
#include "caafs_socket.h"
#include "caafs_struct.h"

policy policies[MAX_POLICIES]={'\0',};

/*it might be reused when the policies are newly updated.*/
DIR* POLICY_DIR=NULL;

/*init the policy array & read all policies' json from POLICY_PATH*/
int aggregator_init()
{
    memset(policies,0,sizeof(policies)); /*init the 정책배열*/
    
    return 0;
}

/*=========================== socket dgram =================================*/


/*mk dir for sock and clean sock files if already exist, 
유닉스는 소켓 생성 시 기존 파일이 있다면 에러남.*/
int set_sock_env(const char* cwd)
{
    char* temp = malloc(MAX_PATH_LENGTH);
    strcpy(temp,cwd);
    strcat(temp,"/sock");
    
    fprintf(stdout,"[SOCKENV] temp dir : %s\n",temp);

    /*make dir for sock & check existence of socket file and directory*/
    if((mkdir(temp,0755) != 0) && (errno != EEXIST))
    { fprintf(stderr,"[SOCKENV] mkdir failed.\n"); perror(errno); exit(1);}
    /*이미 socket file 있는 경우는 삭제*/
    else if(errno == EEXIST) 
    {
        /*소켓 파일 이름들 넣기, 이미 존재하는 소켓 파일 삭제*/
        strcat(temp,"/");
        strcat(temp,AGGREGATOR_SOCKET); /*지우고 싶은 소켓 파일*/
        if(unlink(temp)&& errno != ENOENT)
        {fprintf(stderr,"[SOCKENV] unlink failed.\n"); perror(errno); exit(1);}
        dirname(temp); /*다시 부모 경로로 만듦*/
    }

    free(temp);
}

/*=========================== shared mem =================================*/
// static Rule* shm_context;
static BTDevice* shm_context_bt;
static sem_t* shm_sema;

void shm_init()
{
    /*================ shared mem ===============*/
    fprintf(stdout,"shm settings.\n");
    int fd_shm = shm_open(SHM_NAME,O_CREAT | O_RDWR, 0600);

    size_t shm_size = sizeof(BTDevice)*MAX_BT_DEVICE;
    /*memory 공간 확보*/
    ftruncate(fd_shm,shm_size);

    /*공유 메모리를 이 프로세스 주소공간에 매핑, 변경 사항이 다른 프로세스에도 즉시 반영*/
    shm_context_bt = mmap(NULL,shm_size,PROT_READ|PROT_WRITE, MAP_SHARED,fd_shm,0);
    memset(shm_context_bt,0,shm_size);

    /*make semaphore, 1: "unlocked"*/
    shm_sema = sem_open(SEM_NAME,O_CREAT,0600, 1);

    close(fd_shm);
    fprintf(stdout,"shm settings ended.\n");

}

void shm_update(BTDevice* new_context_bt)
{
    /*lock SEMA*/
    sem_wait(shm_sema);
    memcpy(shm_context_bt,new_context_bt,sizeof(BTDevice)*MAX_BT_DEVICE);
    
    fprintf(stdout,"shared mem updated.\n");
    fprintf(stdout,"~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");
    for (size_t i = 0; i < MAX_BT_DEVICE; i++)
    {
        if(new_context_bt[i].rssi == 0) break;
        fprintf(stdout,"MAC: %s, RSSI: %d\n", \
                        shm_context_bt[i].mac,shm_context_bt[i].rssi);
        
        
    }
    fprintf(stdout,"~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\n");
    
    sem_post(shm_sema); /*unlock SEMA*/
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
    /*===================================== init aggregator ======================================*/
    if(aggregator_init() == 1) return 1;
    
    char* cwd = getcwd(NULL,0); /*동적 할당: 현재 작업 경로 얻기*/
    fprintf(stdout,"CWD: %s\n",cwd);
    if(cwd == NULL) { fprintf(stderr,"[MAIN] getcwd failed.\n"); return 1;}

    /*================================ unix socket communication ==============================*/
    /*소켓용 환경 만들기*/
    if(set_sock_env(cwd) != 0)
    { fprintf(stderr,"[MAIN] set_sock_env failed.\n"); return 1;}

    /* 경로 생성*/
    char* sock_path = malloc(MAX_PATH_LENGTH);
    strcpy(sock_path,cwd);
    strcat(sock_path,"/sock");
    strcat(sock_path,"/");
    strcat(sock_path,AGGREGATOR_SOCKET);

    fprintf(stdout,"sock_path: %s\n",sock_path);
    /*소켓 만들기*/
    /*fd 생성*/
    int aggregator_socket = socket(PF_FILE,SOCK_DGRAM,0); /*연결 유지해야하면 SOCK_STREAM*/
    
    /*binding*/
    struct sockaddr_un addr;
    addr.sun_family = AF_UNIX; /*Unix domain socket임을 명시*/
    
    strcpy(addr.sun_path,sock_path); /*set socket path*/
    free(sock_path);

    bind(aggregator_socket,(struct sockaddr*)&addr,sizeof(addr));

    char sock_buff[MAX_POLICY_LENGTH] = {'\0',};

    /*================================ shared mem ===============================*/
    shm_init();
    
    Rule current_context; /*새 문맥 담을 구조체,공유 메모리 업데이트 겸용*/
    memset(&current_context,0,sizeof(Rule));
    strcpy(current_context.date,"2026-03-22");
    strcpy(current_context.time,"19:09");
    strcpy(current_context.days[0],"SUN");
    strcpy(current_context.prog,"testing shm_mem");
    
    /* =============================== epoll ===================================*/


    int fd_epoll = epoll_create(1024);
    if(fd_epoll== -1){ printf("[MAIN] epoll creation Failed.\n"); return 1;}


    /*감시 할 이벤트 설정*/
    struct epoll_event event[10]; 
    event[0].events = EPOLLIN;
    event[0].data.fd = aggregator_socket;
    /*이벤트 등록*/
    epoll_ctl(fd_epoll,EPOLL_CTL_ADD,aggregator_socket,&event[0]); 



    struct epoll_event events[10]; /*발생한 이벤트들을 담을 대기열, 데이터는 없고 알리기만 함*/
    /*계속 돌면서 감지기에서 이벤트 오기를 대기*/
    while(1)
    {
        /*이벤트 처리하는 동안 온 이벤트는 최대 10개 담을 수 있음, 즉각 반응*/
        int event_cnt = 0; /* 그동안 온 이벤트 수*/
        event_cnt = epoll_wait(fd_epoll, events, 10, -1); /*-1 == 무한대기*/
        if(event_cnt == -1) { fprintf(stderr,"[EPOLL] epoll_wait failed.\n"); return 1;}
    
        /*이벤트 처리*/
        for (size_t i = 0; i < event_cnt; i++)
        {
            /*이벤트 구분*/
            
            if(events[i].data.fd == aggregator_socket)/*특정 소켓에서 온 이벤트라면*/
            {
                /*이벤트별 처리*/
                
                BTDevice buf[20]={0,};
                /*epoll은 알려주기만 하고 실제 데이터는 받아와야함.*/
                recvfrom(aggregator_socket, buf, sizeof(buf), 0, NULL, NULL);
                fprintf(stdout,"sock buff :\n",sock_buff);
                for (size_t i = 0; i < 20; i++)
                {
                    fprintf(stdout, "MAC: %s, RSSI: %d\n",buf[i].mac,buf[i].rssi);
                }

                shm_update(buf);

            }
            else/*그 외에서 온 입력이라면*/
            {
                fprintf(stderr,"[EPOLL] unidentified err.\n");
            }
        }
    
    }   




    close(aggregator_socket);
    free(cwd);
    monitor_destroy();
    return 0;

}