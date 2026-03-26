#define _DEFAULT_SOURCE /*DT_REG를 감싼 dirent.h의 __USE_MISC 매크로를 활성화:gemini*/
#include "context_monitor.h"
#include "shm_context.h"

#define EXAMPLE_SOCK_NAME "example_sock.sock" /*.sock 는 없어도 됨*/

policy policies[MAX_POLICIES]={'\0',};

/*it might be reused when the policies are newly updated.*/
DIR* POLICY_DIR=NULL;

/*init the policy array & read all policies' json from POLICY_PATH*/
int monitor_init()
{
    memset(policies,0,sizeof(policies)); /*init the 정책배열*/
    
    /*======================= reading policies =======================*/
    /*open dir to read the policy files list*/
    POLICY_DIR = opendir(POLICY_PATH);
    if(POLICY_DIR == NULL){printf("[MONITOR] opendir failed.\n"); return 1;}

    struct dirent* dent;
    FILE* tmp_fp = NULL;
    /*read all the files in POLICY_PATH*/
    while((dent = readdir(POLICY_DIR)) !=NULL)
    {
        /*자기 자신, 부모 폴더 스킵*/
        if (strcmp(dent->d_name, ".") == 0 || strcmp(dent->d_name, "..") == 0) continue;   
        if((dent->d_type) != DT_REG) /*파일이 아니라면*/
        {
            continue;
        }
        printf("[MONITOR] init: read file %s\n",dent->d_name);

        /*======================== parsing json ========================*/
        /*make some path*/
        char temp_path[MAX_PATH_LENGTH]= {'\0',};
        snprintf(temp_path,sizeof(temp_path),"%s/%s",POLICY_PATH,dent->d_name);/*하드코딩 주의*/
        fprintf(stdout,"%s/%s\n",POLICY_PATH,dent->d_name);/*하드코딩 주의*/
        
        tmp_fp = fopen(temp_path,"r");
        if(tmp_fp == NULL){ printf("[MONITOR] init: fopen %s failed.\n",temp_path); return 1;}
        
        /*get size for making a buffer*/
        if(fseek(tmp_fp,0,SEEK_END)){fprintf(stderr,"[MONITOR] init: fseek failed.\n"); return 1;}
        long size = ftell(tmp_fp);
        rewind(tmp_fp);

        fprintf(stdout,"size of buffer: %ld\n",size);
        
        /* read the whole content of json file*/
        char* buff_json = malloc(size+1);
        fread(buff_json,size,1,tmp_fp);
        buff_json[size]='\0';
        fclose(tmp_fp);
        
        /*parsing*/
        cJSON* json_root = cJSON_Parse(buff_json);
        free(buff_json);

        if(json_root == NULL)
        {
            printf("[MONITOR]JSON_ROOT Parsing Failed.\n");
            return 1;
        }

        /*read elements*/
        cJSON* condi = cJSON_GetObjectItem(json_root,"conditions");
        cJSON* rules = cJSON_GetObjectItem(condi,"rules");
        cJSON* rule0 = cJSON_GetArrayItem(rules,0);
        cJSON* end = cJSON_GetObjectItem(rule0,"end");
        if(cJSON_IsString(end))
        {
            fprintf(stdout,"end time : %s\n",end->valuestring);
        }
        /*free cJSON*/
        cJSON_Delete(json_root);

    }

    return 0;
}

/*mk dir for sock and clean sock files if already exist, 유닉스는 소켓 생성 시 기존 파일이 있다면 에러남.*/
int set_sock_env(const char* cwd)
{
    char* temp = strdup(cwd); /*CAAFS's path*/
    strcat(temp,"/sock");
    
    fprintf(stdout,"[SOCKENV] temp dir : %s\n",temp);

    /*make dir for sock & check existence of socket file and directory*/
    if((mkdir(temp,0755) != 0) && (errno != EEXIST))
    { fprintf(stderr,"[SOCKENV] mkdir failed.\n"); perror(errno); exit(1);}
    else if(errno == EEXIST) /*이미 socket file 있는 경우는 삭제*/
    {
        /*소켓 파일 이름들 넣기, 이미 존재하는 소켓 파일 삭제*/
        strcat(temp,"/");
        strcat(temp,EXAMPLE_SOCK_NAME); /*지우고 싶은 소켓 파일*/
        if(unlink(temp)&& errno != ENOENT)
        {fprintf(stderr,"[SOCKENV] unlink failed.\n"); perror(errno); exit(1);}
        dirname(temp); /*다시 부모 경로로 만듦*/
    }


    free(temp);

}


static Rule* shm_context;
static sem_t* shm_sema;

void shm_init()
{
    /*================ shared mem ===============*/
    fprintf(stdout,"shm settings.\n");
    int fd_shm = shm_open(SHM_NAME,O_CREAT | O_RDWR, 0600);
    /*memory 공간 확보*/
    ftruncate(fd_shm,sizeof(Rule));

    /*공유 메모리를 이 프로세스 주소공간에 매핑, 변경 사항이 다른 프로세스에도 즉시 반영*/
    shm_context = mmap(NULL,sizeof(Rule),PROT_READ|PROT_WRITE, MAP_SHARED,fd_shm,0);
    memset(shm_context,0,sizeof(Rule));

    /*make semaphore, 1: "unlocked"*/
    shm_sema = sem_open(SEM_NAME,O_CREAT,0600, 1);

    close(fd_shm);
}

void shm_update(Rule* new_context)
{
    sem_wait(shm_sema);
    memcpy(shm_context,new_context,sizeof(*shm_context));
    fprintf(stdout,"=========\n%s, %s, %s, %s,\n=========\n", \
        shm_context->date,shm_context->time,shm_context->days,shm_context->prog);
    
    sem_post(shm_sema);

}

/*end of the contxt_monitor*/
void monitor_destroy()
{
    printf("[MONITOR] Ended.\n");
    return;
};

int main()
{
    /*===================== init monitor ======================*/
    if(monitor_init() == 1) return 1;
    
    char* cwd = getcwd(NULL,0); /*동적 할당: 현재 작업 경로 얻기*/
    fprintf(stdout,"CWD: %s\n",cwd);
    if(cwd == NULL) { fprintf(stderr,"[MAIN] getcwd failed.\n"); return 1;}

    /*================ unix socket communication ==============*/
    /*소켓용 환경 만들기*/
    if(set_sock_env(cwd) != 0)
    { fprintf(stderr,"[MAIN] set_sock_env failed.\n"); return 1;}

    /* 경로 생성*/
    char* sock_path = strdup(cwd);
    strcat(sock_path,"/sock");
    strcat(sock_path,"/");
    strcat(sock_path,EXAMPLE_SOCK_NAME);

    fprintf(stdout,"sock_path: %s\n",sock_path);
    /*소켓 만들기*/
    /*fd 생성*/
    int example_socket = socket(PF_FILE,SOCK_DGRAM,0); /*연결 유지해야하면 SOCK_STREAM*/
    
    /*binding*/
    struct sockaddr_un addr;
    addr.sun_family = AF_UNIX; /*Unix domain socket임을 명시*/
    
    strcpy(addr.sun_path,sock_path); /*set socket path*/
    free(sock_path);

    bind(example_socket,(struct sockaddr*)&addr,sizeof(addr));

    char sock_buff[MAX_POLICY_LENGTH] = {'\0',};

    /*================ shared mem ===============*/
    shm_init();
    
    Rule current_context; /*새 문맥 담을 구조체,공유 메모리 업데이트 겸용*/
    memset(&current_context,0,sizeof(Rule));
    strcpy(current_context.date,"2026-03-22");
    strcpy(current_context.time,"19:09");
    strcpy(current_context.days[0],"SUN");
    strcpy(current_context.prog,"testing shm_mem");
    
    /* =============== epoll ===================*/


    int fd_epoll = epoll_create(1024);
    if(fd_epoll== -1){ printf("[MAIN] epoll creation Failed.\n"); return 1;}


    /*감시 할 이벤트 설정*/
    struct epoll_event event[10]; 
    event[0].events = EPOLLIN;
    event[0].data.fd = example_socket;
    /*이벤트 등록*/
    epoll_ctl(fd_epoll,EPOLL_CTL_ADD,example_socket,&event[0]); 



    struct epoll_event events[10]; /*발생한 이벤트들을 담을 대기열*/
    /*계속 돌면서 감지기에서 이벤트 오기를 대기*/
    while(1)
    {
        /*이벤트 처리하는 동안 온 이벤트는 최대 10개 담을 수 있음, 즉각 반응*/
        int event_cnt = 0; /* 그동안 온 이벤트 수*/
        event_cnt = epoll_wait(fd_epoll, events, 10, -1); /*-1 == 무한대기*/
        if(event_cnt == -1) { fprintf(stderr,"[EPOLL] epoll_wait failed.\n"); return 1;}
    
        for (size_t i = 0; i < event_cnt; i++)
        {
            /*이벤트 구분*/
            
            if(events[i].data.fd == example_socket)/*특정 소켓에서 온 이벤트라면*/
            {
                /*이벤트 처리*/
                
                /*epoll은 알려주기만 함*/
                /* 실제 데이터는 받아오기*/
                recvfrom(example_socket, sock_buff, sizeof(sock_buff), 0, NULL, NULL);
                fprintf(stdout,"sock buff :%s\n",sock_buff);
                
                /*copy to 전달용 문맥구조체*/
                strcpy(current_context.prog,sock_buff);
                /*update shared context*/
                shm_update(&current_context);

            }
            else/*그 외에서 온 입력이라면*/
            {
                fprintf(stderr,"[EPOLL] unidentified err.\n");
            }
        }
    
    }   
    /*while끝*/




    close(example_socket);
    free(cwd);
    monitor_destroy();
    return 0;

}