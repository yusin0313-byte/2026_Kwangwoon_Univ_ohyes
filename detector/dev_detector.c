#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(자르기), snprintf(스트링 만들기)*/
#include <errno.h>
#include <ctype.h>  /* isalpha (ANSI제거용)*/
#include <time.h>   /* localtime, time */
#include <stdint.h> /* uint64_t */

#include "caafs_socket.h" /*socket headers and name*/
#include "caafs_struct.h" /*Wifi, Gateway*/

#include <ncurses.h> /*모니터링용 출력*/
#include <dirent.h>


/*============================ socket =============================*/
/* socket for sending data*/
int aggregator_sock_fd = -1;
struct sockaddr_un addr;

/* set_socket: Aggregator로 전송할 유닉스 DGRAM 소켓 생성.
 *   인자: 없음.
 *   반환: 성공 0, 실패 -1.
 */
int set_socket()
{
    fprintf(stdout,"Device detector's set_socket()\n");
    fprintf(stdout,"Device sock_path: %s\n",AGGREGATOR_SOCKET);

    /*소켓 만들기*/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0);
    if (aggregator_sock_fd < 0) return -1;   // 생성 실패

    /*목적지 설정*/
    addr.sun_family = AF_UNIX;               /*Unix domain socket임을 명시*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;                                // 성공
}


/*============================================================ Dev ===================================================*/
typedef struct 
{
    char syspath[256];   // remove 매칭용, 내부 전용 (전송 안 함)
    DeviceInfo info;    //전달 용 데이터 모음
} DevEntry;

DevEntry dev_table[DEVICE_MAX]; //remove 된 장치 파악 용 배열 + 전달할 DeviceInfo
int dev_table_count = 0;


void send_table(void)
{
    DGRAM_Event ev;
    memset(&ev,0,sizeof(ev));

    ev.type= DEVICE;
    ev.timestamp = time(NULL); /*이 장치 목록을 보내는 시각*/

    ev.data.Devices.count = dev_table_count;

    
    for (int i = 0; i < dev_table_count; i++)
    {
        ev.data.Devices.list[i] = dev_table[i].info;
    }

    sendto(aggregator_sock_fd, &ev, sizeof(ev),0,(struct sockaddr*)&addr, sizeof addr);
    
}

// dedup: 이미 있으면 인덱스, 없으면 -1. 장치 하나인데 중복 입력 되는 케이스 제거.
int find_dup(const char *sub, const char *model, const char *serial,const char* name) 
{
    for (int i = 0; i < dev_table_count; i++) 
    {
        if (strcmp(dev_table[i].info.subsystem, sub)) continue;

        if (!strcmp(sub, "input")) 
        {                    
            // role + name으로 dedup (같은 장치의 event 다발만 합침)
            if (!strcmp(dev_table[i].info.model, model) && !strcmp(dev_table[i].info.name, name)) return i;
        } 
        else if (!strcmp(sub, "drm")) 
        {               
            // drm: dedup 안 함
            continue;
        } 
        else 
        {                                        
            // usb/block: model+serial
            if (!strcmp(dev_table[i].info.model, model)&& !strcmp(dev_table[i].info.serial, serial)) return i;
        }
    }
    return -1;
}

void dev_table_add(const char *syspath, const char *sub, const char *model, const char *serial, const char* name) 
{
    if (find_dup(sub, model, serial,name) >= 0) return;      // 중복 → 무시
    
    if (dev_table_count >= DEVICE_MAX) return;           // 꽉참 가드
    
    DevEntry *e = &dev_table[dev_table_count++];
    
    snprintf(e->syspath, 256, "%s", syspath);
    snprintf(e->info.subsystem, 16, "%s", sub);
    snprintf(e->info.name, 64, "%s", name);
    snprintf(e->info.model, 64, "%s", model);
    snprintf(e->info.serial, 64, "%s", serial);
    e->info.connected_at = time(NULL); //connected time
}

void dev_table_remove(const char *syspath) 
{
    for (int i = 0; i < dev_table_count; i++) 
    {
        if (!strcmp(dev_table[i].syspath, syspath)) 
        {
            dev_table[i] = dev_table[dev_table_count - 1]; // 마지막으로 덮고 축소 (BT 방식)
            dev_table_count--;
            return;
        }
    }
}

void dev_table_remove_by_role(const char *sub, const char *model, const char* name) {
    for (int i = 0; i < dev_table_count; i++) 
    {
        //서브 시스템, 모델 명, 이름 일치 시 제거
        if (!strcmp(dev_table[i].info.subsystem, sub)&& !strcmp(dev_table[i].info.model, model)&& !strcmp(dev_table[i].info.name, name)) 
        {      // name도 비교
            dev_table[i] = dev_table[dev_table_count-1];
            dev_table_count--;
            return;
        }
    }
}


/*장치의 자세한 정보 추출*/
void extract_id(struct udev_device *d, char* model, char* serial, char* name) 
{
    const char *sub = udev_device_get_subsystem(d); //-> usb/block/drm/input/sound

    /*서브 시스템 따라서 추출 정보 달라짐*/
    
    // ===== usb: libudev 가 /sys/.../idVendor등의 경로에서 읽어옴 (idVendor/idProduct/serial) =====
    if (!strcmp(sub, "usb")) {// sysattr 함수로 읽어옴
        const char *ven = udev_device_get_sysattr_value(d, "idVendor"); //제조사 16진수 4자리
        const char *pro = udev_device_get_sysattr_value(d, "idProduct");//장치 id 16진수 4자리
        const char *vname = udev_device_get_property_value(d,"ID_VENDOR");      // "Generic"
        const char *mname = udev_device_get_property_value(d,"ID_MODEL");       // "Mass_Storage"
        const char *ser  = udev_device_get_property_value(d,"ID_SERIAL_SHORT");// "A210060E"

        
        // s = udev_device_get_sysattr_value(d, "serial");

        snprintf(model, 64, "%s:%s", ven?ven:"NULL", pro?pro:"NULL");
        snprintf(name, 64, "%s %s", vname?vname:"NULL", mname?mname:"NULL");
        snprintf(serial, 64, "%s", ser?ser:"NULL");
        return;
    }

    
    // ===== drm: status만 (EDID 파싱 skip, VM서 불가) =====
    if (!strcmp(sub, "drm")) {// 모니터와 gpu관련 정보는 status만 (VM이라서)
        const char* s = udev_device_get_sysattr_value(d, "status");   // connected/disconnected
        
        snprintf(model, 64, "NULL"); // 모델 식별 안 함
        snprintf(name,   64, "%s", udev_device_get_sysname(d));      // "커넥터 이름?"
        snprintf(serial, 64, "%s", s?s:"NULL"); // serial 칸에 status 편법으로 넣기
        
        return;
    }

    // ===== input: role만 (mouse/keyboard 유무), 키/마는 시리얼 없다고 하는듯 따라서 유무만 판단 (컴당 키마 1개씩만 쓰는게 일반적이니까)  =====
    if (!strcmp(sub, "input")) {
        const char *is_m = udev_device_get_property_value(d, "ID_INPUT_MOUSE");
        const char *is_k = udev_device_get_property_value(d, "ID_INPUT_KEYBOARD");
        const char *vname = udev_device_get_property_value(d,"ID_VENDOR");   // "Telink"
        const char *mname = udev_device_get_property_value(d,"ID_MODEL");    // "Wireless_Receiver"
    
        if (is_m)      snprintf(model, 64, "mouse");
        else if (is_k) snprintf(model, 64, "keyboard");
        else           snprintf(model, 64, "other");   // 전원버튼 등 → 나중 버림

        snprintf(name, 64, "%s %s", vname?vname:"NULL", mname?mname:"NULL");
        snprintf(serial, 64, "NULL");                      // input serial 무의미
        return;
    }


    // ===== block/input/sound: libudev 에서 가공한 값 가져옴(==property 경로 공통) =====
    const char *vnam = udev_device_get_property_value(d,"ID_VENDOR");
    const char *mnam = udev_device_get_property_value(d,"ID_MODEL");
    const char *ser  = udev_device_get_property_value(d,"ID_SERIAL_SHORT");
    snprintf(name,   64, "%s %s", vnam?vnam:"NULL", mnam?mnam:"NULL");
    snprintf(model,  64, "%s", mnam?mnam:"NULL");
    snprintf(serial, 64, "%s", ser?ser:"NULL");

    return;
}

int keep_device(struct udev_device *d) { //추가적인 필터링, 필요한 장치만 잡게.(가상장치나 내부 ssd같은건 제외, 뺐다끼지 못하니까)
    const char *sub = udev_device_get_subsystem(d);
    if (!sub) return 0; //서브 시스템이 존재하고

    if (!strcmp(sub,"usb"))  //usb중에서
    {
        const char *dt = udev_device_get_devtype(d);
        if (!dt || strcmp(dt,"usb_device")) return 0;   // usb_device 아니면 제외

        const char *ven = udev_device_get_sysattr_value(d,"idVendor");
        if (ven && !strcmp(ven,"1d6b")) return 0;       // 가상 루트허브(Linux Foundation) 제외

        return 1;                                        // 통과
    }
    
    if (!strcmp(sub,"block")) //저장 장치 중에서
    {
        const char *dt = udev_device_get_devtype(d);
        if (!dt || strcmp(dt,"disk")) return 0;        // disk만, partition 제외
        
        const char *bus = udev_device_get_property_value(d,"ID_BUS");
        return bus && !strcmp(bus,"usb");             // USB 저장소만
    }

    if (!strcmp(sub,"drm")) 
    {
        const char *st = udev_device_get_sysattr_value(d,"status");
        return st && !strcmp(st,"connected");   // 연결된 것만 처리
    }

    if (!strcmp(sub,"input")) {   //input에서 : mouse/keyboard만
        return udev_device_get_property_value(d,"ID_INPUT_MOUSE")||udev_device_get_property_value(d,"ID_INPUT_KEYBOARD");
    }

    return 1;  // sound 통과
}

void init_scanning(struct udev* u) //시작 시 스캔 1 회 수행
{
    struct udev_enumerate* e = udev_enumerate_new(u); //enumerate = 현재 상태 스냅샷

    udev_enumerate_add_match_subsystem(e, "usb");    // filter와 동일 5개
    udev_enumerate_add_match_subsystem(e, "block");
    udev_enumerate_add_match_subsystem(e, "drm");
    udev_enumerate_add_match_subsystem(e, "input");
    udev_enumerate_add_match_subsystem(e, "sound");
    udev_enumerate_scan_devices(e);                  // 스캔 실행

    struct udev_list_entry* list = udev_enumerate_get_list_entry(e), *entry;

    udev_list_entry_foreach(entry, list)
    {
        const char* path = udev_list_entry_get_name(entry);
        struct udev_device* d = udev_device_new_from_syspath(u, path);
        
        if(!d) continue;
        if (!keep_device(d)) { udev_device_unref(d); continue; }


        /*속성 추출*/
        const char* sub = udev_device_get_subsystem(d);

        char model[64], serial[64], name[64];
        extract_id(d, model, serial, name);

        dev_table_add(path, sub, model, serial,name);

        printf("[init] sub=\"%s\" name=\"%s\" model=\"%s\" serial=\"%s\" | count=%d\n", sub, name, model, serial, dev_table_count);
        
        udev_device_unref(d); //할당 해제

    }
    udev_enumerate_unref(e); //할당해제
}


int main()
{
    /*socket settings*/
    if (set_socket() == -1) { printf("[Device] socket setting failure.\n"); return 1; }



    struct udev *u = udev_new(); // udev 컨텍스트 생성 (모든 API 시작점)
    struct udev_monitor *m = udev_monitor_new_from_netlink(u, "udev");  // netlink 기반 모니터 생성 (커널 이벤트 수신용), udevd(데몬)이 주는 모든 값 수신
    //netlink = 커널과 유저공간 통신 소켓.
    
    /*모니터 filter 설정, 필요없는 이벤트는 안받음*/
    udev_monitor_filter_add_match_subsystem_devtype(m,"usb","usb_device");  //usb로 연결하는 장치 전반, 그 중 usb_device만 받음(장치당 1개)
    udev_monitor_filter_add_match_subsystem_devtype(m,"block","disk");        //저장 장치, NULL 쓰면 저장 장치 서브 시스템 전체를 받음, 파티션은 안받게    
    udev_monitor_filter_add_match_subsystem_devtype(m,"drm",NULL);          //display
    udev_monitor_filter_add_match_subsystem_devtype(m,"input",NULL);        // 키보드 마우스 등 입력장치
    udev_monitor_filter_add_match_subsystem_devtype(m,"sound",NULL);        //오디오 장치


    udev_monitor_enable_receiving(m); // 수신 활성화 (이 호출 후부터 이벤트 큐잉 시작)
    
    init_scanning(u);//시작 전 스캔 1회 수행
    send_table(); //스캔 정보 전달

    int fd = udev_monitor_get_fd(m);  // 모니터 fd 획득, 이벤트 큐 내부 보기, 이벤트 왔나 확인용, 쓸데없이 while도는거 방지.

    while (1) 
    {
        /*이벤트 수신*/
        struct udev_device *d = udev_monitor_receive_device(m);  // 이벤트 1건 수신. 논블로킹 → 없으면 NULL 즉시 반환 → busy-wait(CPU 100%)
        if (!d) continue; // 이벤트 없음 → 재시도

        if (!keep_device(d)) { udev_device_unref(d); continue; }

        /*이벤트 필터링, add/remove만 받도록 처리*/
        const char* act = udev_device_get_action(d);
        if (!act) {udev_device_unref(d); continue;} //act 가 NULL 일 가능성 
        if (strcmp(act,"add") && strcmp(act,"remove")) { udev_device_unref(d); continue; }


        /*속성 얻기*/
        const char *sub = udev_device_get_subsystem(d);
        const char *path = udev_device_get_syspath(d);       // remove 매칭용

        char model[64],serial[64],name[64];
        extract_id(d,model,serial,name);

        if (!strcmp(act, "add"))    
            dev_table_add(path, sub, model, serial,name);
        else
        {
            if (!strcmp(sub,"input")) dev_table_remove_by_role(sub, model,name);  // role로 매칭
            else                      dev_table_remove(path);                     // syspath로 매칭
        }

        send_table(); //send data to aggregator.
        
        printf("[%s] sub=\"%s\" name=\"%s\" model=\"%s\" serial=\"%s\" | count=%d\n", act, sub, name, model, serial, dev_table_count);


        udev_device_unref(d);   // 장치 객체 해제 (필수, 이벤트마다 안 하면 누수)
    }



}