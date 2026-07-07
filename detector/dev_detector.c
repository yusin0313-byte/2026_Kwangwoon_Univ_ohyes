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

#include <libudev.h> //udev API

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

int main()
{
    /*socket settings*/
    if (set_socket() == -1) { printf("[Device] socket setting failure.\n"); return 1; }



    struct udev *u = udev_new(); // udev 컨텍스트 생성 (모든 API 시작점)
    struct udev_monitor *m = udev_monitor_new_from_netlink(u, "udev");  // netlink 기반 모니터 생성 (커널 이벤트 수신용), udevd(데몬)이 주는 모든 값 수신
    //netlink = 커널과 유저공간 통신 소켓.
    
    /*모니터 filter 설정, 필요없는 이벤트는 안받음*/
    udev_monitor_filter_add_match_subsystem_devtype(m,"usb","usb_device");  //usb로 연결하는 장치 전반, 그 중 usb_device만 받음(장치당 1개)
    udev_monitor_filter_add_match_subsystem_devtype(m,"block",NULL);        //저장 장치 및 파티션, NULL 쓰면 저장 장치 서브 시스템 전체를 받음
    udev_monitor_filter_add_match_subsystem_devtype(m,"drm",NULL);          //display
    udev_monitor_filter_add_match_subsystem_devtype(m,"input",NULL);        // 키보드 마우스 등 입력장치
    udev_monitor_filter_add_match_subsystem_devtype(m,"sound",NULL);        //오디오 장치


    udev_monitor_enable_receiving(m); // 수신 활성화 (이 호출 후부터 이벤트 큐잉 시작)
    
    int fd = udev_monitor_get_fd(m);  // 모니터 fd 획득, 이벤트 큐 내부 보기, 이벤트 왔나 확인용, 쓸데없이 while도는거 방지.

    while (1) 
    {
        /*이벤트 수신*/
        struct udev_device *d = udev_monitor_receive_device(m);  // 이벤트 1건 수신. 논블로킹 → 없으면 NULL 즉시 반환 → busy-wait(CPU 100%)
        if (!d) continue; // 이벤트 없음 → 재시도

        /*이벤트 필터링, add/remove만 받도록 처리*/
        const char* act = udev_device_get_action(d);
        if (!act) {udev_device_unref(0); continue;} //act 가 NULL 일 가능성 
        if (strcmp(act,"add") && strcmp(act,"remove")) { udev_device_unref(d); continue; }


        /*속성 얻기*/
        const char *sub = udev_device_get_subsystem(d);
        const char *ven = udev_device_get_sysattr_value(d, "idVendor");  //제조사 //  usb: "046d", 없으면 NULL
        const char *pro = udev_device_get_sysattr_value(d, "idProduct"); //모델명
        const char *ser = udev_device_get_sysattr_value(d, "serial");    // 없으면 NULL

        printf("act=%s sub=%s ven=%s pro=%s ser=%s\n", act, sub, ven?ven:"NULL", pro?pro:"NULL", ser?ser:"NULL");// NULL 가드, 3항 연산자


        udev_device_unref(d);   // 장치 객체 해제 (필수, 이벤트마다 안 하면 누수)
    }



}