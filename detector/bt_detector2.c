#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(자르기), snprintf(스트링 만들기)*/
#include <errno.h>

#include <ctype.h> /* isalpha (ANSI제거용)*/

#include "caafs_socket.h"

#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>
#include <bluetooth/hci_lib.h>

#define MAX_PATH_LENGTH 256

int main()
{
    char* cwd = getcwd(NULL,0); /*동적 할당: 현재 작업 경로 얻기*/
    fprintf(stdout,"CWD: %s\n",cwd);
    if(cwd == NULL) { fprintf(stderr,"[MAIN] getcwd failed.\n"); return 1;}

    /* 경로 생성*/
    char* sock_path = malloc(MAX_PATH_LENGTH);
    strcpy(sock_path,cwd);
    dirname(sock_path);
    strcat(sock_path,"/sock");
    strcat(sock_path,"/");
    strcat(sock_path,MONITOR_SOCKET);

    fprintf(stdout,"bt's sock_path: %s\n",sock_path);
    /*소켓 만들기*/
    /*fd 생성*/
    int monitor_socket = socket(AF_UNIX,SOCK_DGRAM,0); 
    
    /*목적지 설정*/
    struct sockaddr_un addr;
    addr.sun_family = AF_UNIX; /*Unix domain socket임을 명시*/
    
    strcpy(addr.sun_path,sock_path); /*set socket path*/
    free(sock_path);

    /*전송 메세지 작성 및 전송*/
    char msg[256] = {'\0',};
    strcpy(msg,"initial msg\n");
    // sendto(monitor_socket,&msg,sizeof(msg),0,(struct sockaddr*)&addr,sizeof(addr));

    free(cwd);


    /*===================== bluetooth coding ========================*/
    //gcc -Wall -I../include -o bt2 bt_detector2.c -lbluetooth
    //sudo ./bt2

    // dev_id = hci_get_route(NULL);
    int dev_id = hci_devid("hci1");
    int sock = hci_open_dev(dev_id);
    if (dev_id < 0 || sock < 0) {
        perror("opening bt hci socket");
        exit(1);
    }

    hci_le_set_scan_parameters(sock, 0x01, htobs(0x10), htobs(0x10),0x00,0x00,1000);
    hci_le_set_scan_enable(sock, 0x01, 0x00, 1000);

    struct hci_filter nf;
    hci_filter_clear(&nf);
    hci_filter_set_ptype(HCI_EVENT_PKT, &nf);
    hci_filter_set_event(EVT_LE_META_EVENT, &nf);
    setsockopt(sock, SOL_HCI, HCI_FILTER, &nf, sizeof(nf));

    uint8_t buf[HCI_MAX_EVENT_SIZE];

    while (1) {
        read(sock, buf, sizeof(buf));

        evt_le_meta_event *meta = (void*)(buf + HCI_EVENT_HDR_SIZE + 1);
        if (meta->subevent != EVT_LE_ADVERTISING_REPORT) continue;

        le_advertising_info *adv = (void*)(meta->data + 1);
        /*MAC추출*/
        char mac[18];
        ba2str(&adv->bdaddr, mac);

        /*RSSI*/
        int8_t rssi = *(int8_t*)(adv->data + adv->length);

        /*이름*/
        char name[248] = "[unknown]";
        uint8_t *ptr = adv->data;
        uint8_t *end = ptr + adv->length;
        while (ptr < end) {
            uint8_t len  = ptr[0];
            if (len == 0) break;
            uint8_t type = ptr[1];
            if (type == 0x08 || type == 0x09) {
                memcpy(name, ptr + 2, len - 1);
                name[len - 1] = '\0';
                break;
            }
            ptr += len + 1;
        }

        if(strstr(mac,TARGET_ID))
            printf("MAC: %s, NAME:%-30s, RSSI: %d\n", mac, name, rssi);
    }

    hci_le_set_scan_enable(sock, 0x00, 0x00, 1000);
    hci_close_dev(sock);



    // char buffer[256] = {'\0',};
    // while(fgets(buffer,sizeof(buffer),fp_bt))
    // {
    //     /*ANSI 로 색 넣어서 출력함. 일반 문자열로는 안됨*/
    //     if(strstr(buffer,"NEW")|| strstr(buffer,"DEL"))
    //     {
    //         fprintf(stdout,"fgets:: %s\n",buffer);
    //         fflush(stdout);
    //     }
    //     /*블루투스 비콘 찾으면 전달*/
    //     if(strstr(buffer,TARGET_ID) && (strstr(buffer,"NEW")|| strstr(buffer,"DEL")))
    //     {
    //         strcpy(msg,buffer);
    //         sendto(monitor_socket,&msg,sizeof(msg),0,(struct sockaddr*)&addr,sizeof(addr));
    //         // strcpy(msg,buffer);
    //     }

    // }

    return 0;

}
