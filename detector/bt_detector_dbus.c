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

#include "caafs_socket.h" /*socket headers and name*/
#include "caafs_struct.h" /*Wifi*/

/*블루투스 용 */
#include <glib.h> /*확장 버전 libc*/
#include <gio/gio.h> /*io 관련*/

/* 화면 출력 */
#include <ncurses.h>

/*탐색 및 저장용*/

#define MAX_DEVICE 256
#define BT_EXPIRE_SEC 30
#define RSSI_THRESHOLD -80



//주변 bt 장치들 관련 변수
BTDevice table[256] = {0,};
int table_size = 0;

//연결된 bt 장치들 관련 변수
BTDevice connected[MAX_CONNECTED_BT];
int connected_size = 0;


GDBusConnection *conn = NULL;

static int tick = 0;

/*============================ socket =============================*/
/* socket for sending data*/
int aggregator_sock_fd = -1;
struct sockaddr_un addr;
int set_socket()
{
    fprintf(stdout,"BT detector's set_socket()\n");

    /* 경로 생성*/
    fprintf(stdout,"BT sock_path: %s\n",AGGREGATOR_SOCKET);

    /*소켓 만들기*/
    /*sock_fd setting*/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0);

    /*목적지 설정*/
    addr.sun_family = AF_UNIX; /*Unix domain socket임을 명시*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;
}

int send_top20() /*MAX_BT_DEVICE 값이 20 이면 20개*/
{
    /*set sock 안되있으면 취소*/
    if(aggregator_sock_fd == -1)
    {
        return -1;
    }

    /*전달 할 구조체 생성,  값 세팅*/
    DGRAM_Event dgram;
    memset(&dgram, 0, sizeof(DGRAM_Event));
    dgram.type = BT;
    memcpy(dgram.data.bt,table,sizeof(BTDevice)*MAX_BT_DEVICE); /*목록에서 MAX_BT_DEVICE 개 복사해감*/


    /*전송 메세지 작성 및 전송*/
    int sock_send_ret = sendto(aggregator_sock_fd, &dgram,sizeof(DGRAM_Event),0,(struct sockaddr*)&addr,sizeof(addr));

    if (sock_send_ret < 0)
    {
        switch (errno)
        {
            case ENOENT:      // 소켓 파일 없음 (모니터 아직 안 뜸)
                fprintf(stderr, "sendto: 모니터 소켓 없음\n");
                break;
            case ECONNREFUSED: // 모니터 죽어있음
                fprintf(stderr, "sendto: 모니터 연결 거부\n");
                break;
            case EMSGSIZE:    // 메시지 너무 큼
                fprintf(stderr, "sendto: 메시지 크기 초과\n");
                break;
            default:
                fprintf(stderr, "sendto 실패: %s\n", strerror(errno));
                break;
        }

        return -1;
    }

    return 0;
}

int send_connected()
{
    if(aggregator_sock_fd == -1) return -1;

    /* 빈 슬롯 명확히 (Aggregator가 mac[0]=='\0'로 끝 판단) */
    for(int i=connected_size;i<MAX_CONNECTED_BT;i++)
        connected[i].mac[0] = '\0';

    DGRAM_Event dgram;
    memset(&dgram, 0, sizeof(dgram));
    dgram.type = CONNECTED_BT;
    memcpy(dgram.data.connected_bt, connected, sizeof(BTDevice)*MAX_CONNECTED_BT);

    int ret = sendto(aggregator_sock_fd, &dgram, sizeof(DGRAM_Event), 0,(struct sockaddr*)&addr, sizeof(addr));
    if(ret < 0){ fprintf(stderr,"send_connected 실패: %s\n", strerror(errno)); return -1; }

    return 0;
}

/*============================================================================ */

static void copy_device_name(BTDevice *device, const gchar *name)
{
    if (name != NULL && name[0] != '\0')
    {
        g_strlcpy(device->name, name, sizeof(device->name));
    }
}

void update_device(const gchar * mac, gint16 rssi, const gchar *name)
{
    /* RSSI 임계값 미만이면 무시 */
    if (rssi == 0 || rssi == 127) return;
    if (rssi < RSSI_THRESHOLD) return;

    /*기존 탐색*/
    for (size_t i = 0; i < table_size; i++)
    {
        if(strcmp(table[i].mac,mac)==0)
        {
            table[i].rssi = rssi;
            table[i].last_seen = time(NULL);
            copy_device_name(&table[i], name);

            return;
        }
    }

    /*신규 장치라면 */

    if(table_size<MAX_DEVICE)
    {
        snprintf(table[table_size].mac,sizeof(table[0].mac),"%s",mac);
        table[table_size].name[0] = '\0';
        copy_device_name(&table[table_size], name);
        table[table_size].rssi = rssi;
        table[table_size].last_seen = time(NULL);
        table_size++;
    }
}

void update_device_name(const gchar *mac, const gchar *name)
{
    if (name == NULL || name[0] == '\0') return;

    for (size_t i = 0; i < table_size; i++)
    {
        if(strcmp(table[i].mac,mac)==0)
        {
            copy_device_name(&table[i], name);
            return;
        }
    }
}

void remove_device(const gchar *mac)
{
    for (int i = 0; i < table_size; i++) {
        if (strcmp(table[i].mac, mac) == 0) {
            /* 마지막 원소로 덮어쓰고 size 감소 */
            table[i] = table[table_size - 1];
            table_size--;
            return;
        }
    }
}

int compare_rssi(const void *a, const void *b)
{
    BTDevice *da = (BTDevice *)a;
    BTDevice *db = (BTDevice *)b;
    return db->rssi - da->rssi; /* 내림차순 */
}

/*============================== TIMER =========================*/

void scan_connected(void);

gboolean on_timer(gpointer user_data)
{
    time_t now = time(NULL);

    /* 1. 만료 제거 */
    for (int i = 0; i < table_size; ) {
        if (now - table[i].last_seen > BT_EXPIRE_SEC) {
            table[i] = table[table_size - 1];
            table_size--;
        } else {
            i++;
        }
    }

    /* 2. RSSI 내림차순 정렬 */
    qsort(table, table_size, sizeof(BTDevice), compare_rssi);

    erase(); /*모니터링 화면 비우기*/

    /* 기타 출력*/
    struct tm *t = localtime(&(time_t){time(NULL)});
    mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d", t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);

    /* 3. top 20 출력 */

    int top = table_size < 20 ? table_size : 20;
    mvprintw(1,0,"==================== top %d ====================\n", top);
    for (int i = 0; i < top; i++)
    {
        mvprintw(i+2,0, "%d. [%s] MAC: %s, RSSI: %d dBm, last seen: %lld",i + 1, table[i].name, table[i].mac, table[i].rssi,table[i].last_seen);
    }
    mvprintw(top+2,0,"================================================\n", top);


    /* 4. 연결된 bt 장치 출력 (8개)*/
    scan_connected();   /* connected[] 갱신 */

    mvprintw(top+4,0,"============ CONNECTED BT (%d) ============", connected_size);
    for(int i=0;i<connected_size;i++)
    {
        mvprintw(top+5+i,0,"CONN. [%s] MAC: %s, last seen: %lld", connected[i].name, connected[i].mac, connected[i].last_seen);
    }

    refresh();/*모니터링 화면 새로고침*/

    /*sending data to aggregator*/
    int send_top20_ret = send_top20();
    if(send_top20_ret == -1)
    {
        endwin();
        fprintf(stderr,"[on_timer] send_top 20 ERR.\n");
        exit(1);
    }

    send_connected(); //connected devices list sending

    return G_SOURCE_CONTINUE;
}

/*===============================BT==============================*/
// /org/bluez/hci0/dev_54_44_A3_EB_CF_75 → 54:44:A3:EB:CF:75
void extract_mac(const gchar *object_path, gchar *mac, gsize mac_size)
{
    const gchar *dev = strrchr(object_path, '/');
    /*없다면, 못찾았다면*/
    if (!dev || strncmp(dev + 1, "dev_", 4) != 0) {
        snprintf(mac, mac_size, "unknown");
        return;
    }
    const gchar *p = dev + 5; // "dev_" 건너뜀
    snprintf(mac, mac_size,
        "%c%c:%c%c:%c%c:%c%c:%c%c:%c%c",
        p[0],p[1], p[3],p[4], p[6],p[7],
        p[9],p[10], p[12],p[13], p[15],p[16]);
}

void extract_device_name(GVariant *properties, gchar *name, gsize name_size)
{
    name[0] = '\0';

    GVariant *name_v = g_variant_lookup_value(properties, "Name", G_VARIANT_TYPE_STRING);
    if (name_v)
    {
        const gchar *value = g_variant_get_string(name_v, NULL);
        if (value != NULL && value[0] != '\0')
        {
            g_strlcpy(name, value, name_size);
            g_variant_unref(name_v);
            return;
        }
        g_variant_unref(name_v);
    }

    GVariant *alias_v = g_variant_lookup_value(properties, "Alias", G_VARIANT_TYPE_STRING);
    if (alias_v)
    {
        const gchar *value = g_variant_get_string(alias_v, NULL);
        if (value != NULL && value[0] != '\0')
        {
            g_strlcpy(name, value, name_size);
        }
        g_variant_unref(alias_v);
    }
}

/* 연결된 BT 장치 조회 */
/* Discovery(주변 스캔)와 별개 경로.
   이미 BlueZ에 등록·연결된 장치를 GetManagedObjects로 직접 질의한다.
   반환 구조 a{oa{sa{sv}}}:
     o        → 객체 경로 (/org/bluez/hci1/dev_XX_XX...)
     a{sv}    → 인터페이스별 프로퍼티 (org.bluez.Device1: {Connected, Name...})
   이 중 Device1 인터페이스가 있고 Connected==true인 것만 connected[]에 담는다. */
void scan_connected()
{
    GError *err = NULL;

    /* 1. BlueZ에 등록된 전체 객체 목록 요청.
       반환 타입을 명시(a{oa{sa{sv}}})해야 파싱이 안전하다. */
    GVariant *reply = g_dbus_connection_call_sync(conn,
        "org.bluez", "/",                              /* 서비스, root 경로 */
        "org.freedesktop.DBus.ObjectManager",          /* 인터페이스 */
        "GetManagedObjects",                           /* 메서드 */
        NULL, G_VARIANT_TYPE("(a{oa{sa{sv}}})"),       /* 입력 없음, 반환 타입 */
        G_DBUS_CALL_FLAGS_NONE, -1, NULL, &err);

    if(err){ g_error_free(err); return; }              /* 실패 시 이전 목록 유지하고 종료 */

    connected_size = 0;                                /* 매번 새로 채운다 */

    /* 2. 튜플 껍데기 벗겨 객체 배열만 꺼내기 */
    GVariant *objs;
    g_variant_get(reply, "(@a{oa{sa{sv}}})", &objs);

    GVariantIter it;
    const gchar *path;                                 /* 객체 경로 */
    GVariant *ifaces;                                  /* 그 객체의 인터페이스 딕셔너리 */
    g_variant_iter_init(&it, objs);

    /* 3. 객체마다 순회 */
    while(g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &ifaces))
    {
        /* 이 객체가 org.bluez.Device1 인터페이스를 갖는가? (아니면 어댑터 등 → 건너뜀) */
        GVariant *dev = g_variant_lookup_value(ifaces, "org.bluez.Device1", NULL);

        if(dev)
        {
            /* Connected 프로퍼티 == true 인지 확인 */
            gboolean c = FALSE;
            GVariant *cv = g_variant_lookup_value(dev, "Connected", NULL);
            if(cv){ c = g_variant_get_boolean(cv); g_variant_unref(cv); }

            /* 연결된 장치만 배열에 담기 (최대 MAX_CONNECTED_BT개) */
            if(c && connected_size < MAX_CONNECTED_BT)
            {
                extract_mac(path, connected[connected_size].mac,sizeof(connected[0].mac));  /* 경로 → MAC 변환 (기존 함수 재사용) */

                /*get name*/
                GVariant *nv = g_variant_lookup_value(dev, "Alias", NULL);
                if(nv)
                {
                    snprintf(connected[connected_size].name, sizeof(connected[0].name),
                            "%s", g_variant_get_string(nv, NULL));

                    g_variant_unref(nv);
                }
                else connected[connected_size].name[0] = '\0';

                connected[connected_size].last_seen = time(NULL);
                connected[connected_size].rssi = 0;     /* 연결장치는 RSSI 의미 없음 */
                connected_size++;
            }
            g_variant_unref(dev);
        }
        g_variant_unref(ifaces);                        /* 객체마다 해제 (메모리 누수 방지) */
    }

    /* 4. 정리 */
    g_variant_unref(objs);
    g_variant_unref(reply);
}


void on_interfaces_added(GDBusConnection*conn,const gchar *sender, const gchar *object_path,
    const gchar *iface, const gchar *sig_name,GVariant *params,gpointer user_data)
    /*DBUS 연결 객체, signal 송신측("org.bluez"), 기기 경로("/org/bluez/hci0/dev_AA_BB..."),
    인터페이스 명 , signal이름("interfacesAdded"), 실제 데이터(Mac,Rssi 등), 사용자 데이터*/
{
    struct tm *t = localtime(&(time_t){time(NULL)});
    mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d", t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
    mvprintw(0,30,"  BT event%.*s", tick%20, "|||||||||||||||||||||||||||||||");
    tick++;
    refresh();


    const gchar *path;
    GVariant *iface_dict;

    /*1. object path, interface 딕셔너리 분리*/
    g_variant_get(params,"(o@a{sa{sv}})",&path,&iface_dict);

    /*2. org.bluez.Device1 꺼내기*/
    GVariant *device = g_variant_lookup_value(iface_dict, "org.bluez.Device1",NULL);
    if(!device)
    {
        g_variant_unref(iface_dict);
        return; /*its not bt device, ignore it*/
    }


    /*3. get Mac addr*/
    gchar mac[18] = {0};
    extract_mac(path,mac,sizeof(mac));

    /*4. get RSSI*/
    gint16 rssi = 0;
    GVariant *rssi_v = g_variant_lookup_value(device,"RSSI",NULL);
    if(rssi_v)
    {
        rssi =g_variant_get_int16(rssi_v);
    }

    gchar name[BT_NAME_SIZE] = {0};
    extract_device_name(device, name, sizeof(name));

    // fprintf(stdout,"[NEW] MAC : %s RSSI: %d dBm\n",mac,rssi);
    update_device(mac,rssi,name);

    /*Mem free*/
    if(rssi_v)g_variant_unref(rssi_v);
    g_variant_unref(device);
    g_variant_unref(iface_dict);

    return;
}


void on_properties_changed(GDBusConnection*conn,const gchar *sender, const gchar *object_path,
    const gchar *iface, const gchar *sig_name,GVariant *params,gpointer user_data)
{
    struct tm *t = localtime(&(time_t){time(NULL)});
    mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d", t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
    mvprintw(0,30,"  BT event%.*s", tick%20, "|||||||||||||||||||||||||||||||");
    tick++;
    refresh();

    const gchar *iface_name;
    GVariant *changed;

    /* params 구조: (s, a{sv}, as)
       s     → 변경된 인터페이스명 ("org.bluez.Device1" 등)
       a{sv} → 변경된 프로퍼티 딕셔너리 {"RSSI": <int16 -62>, ...}
       as    → 무효화된 프로퍼티 목록 (사용 안 함) */
    g_variant_get(params, "(&s@a{sv}@as)", &iface_name, &changed, NULL); /*s,@, a{sv} ,@,as를 각 세 변수에 저장 */

    /* org.bluez.Device1 이 아니면 블루투스 기기 변경 아님 → 무시 */
    if (g_strcmp0(iface_name, "org.bluez.Device1") != 0) {
        return;
    }

    gchar mac[18] = {0};
    extract_mac(object_path, mac, sizeof(mac));

    gchar name[BT_NAME_SIZE] = {0};
    extract_device_name(changed, name, sizeof(name));
    update_device_name(mac, name);

    /* RSSI 키가 변경됐는지 확인 */
    GVariant *rssi_v = g_variant_lookup_value(changed, "RSSI", NULL);

    if (rssi_v)
    {
        gint16 rssi = g_variant_get_int16(rssi_v);

        update_device(
            mac,
            rssi,
            name[0] ? name : NULL
        );

        g_variant_unref(rssi_v);
    }
    g_variant_unref(changed);

    return;
}


void on_interfaces_removed(GDBusConnection*conn,const gchar *sender, const gchar *object_path,
    const gchar *iface, const gchar *sig_name,GVariant *params,gpointer user_data)
{

    const gchar *path;
    GVariant *ifaces;

    g_variant_get(params, "(&o@as)", &path, &ifaces);

    /*객체의 여러 인터페이스들 중 org.bluez.Device1 포함 여부 확인*/
    gsize len = g_variant_n_children(ifaces);
    for (gsize i = 0; i < len; i++)
    {
        /* 배열에서 GVariant 하나 꺼내기*/
        GVariant *item = g_variant_get_child_value(ifaces, i);
        /*GV 에서 문자열 꺼내기*/
        const gchar *name = g_variant_get_string(item, NULL);

        if (g_strcmp0(name, "org.bluez.Device1") == 0)
        {
            /*get MAC addr*/
            gchar mac[18] = {0};
            extract_mac(path,mac,sizeof(mac));
            // fprintf(stdout,"[DEL] MAC : %s\n",mac);
            remove_device(mac);

            g_variant_unref(item);
            break;
        }
        g_variant_unref(item);
    }
    g_variant_unref(ifaces);

    return;
}

gchar *find_adapter_path(GDBusConnection *conn)
{
    GError *err = NULL;
    GVariant *objects = g_dbus_connection_call_sync(
        conn,
        "org.bluez",
        "/",
        "org.freedesktop.DBus.ObjectManager",
        "GetManagedObjects",
        NULL,
        G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &err);

    if (objects == NULL) {
        fprintf(stderr, "GetManagedObjects failed: %s\n", err ? err->message : "unknown error");
        if (err) g_error_free(err);
        return NULL;
    }

    GVariantIter *object_iter;
    const gchar *object_path;
    GVariant *interfaces;
    gchar *adapter_path = NULL;

    g_variant_get(objects, "(a{oa{sa{sv}}})", &object_iter);
    while (g_variant_iter_next(object_iter, "{&o@a{sa{sv}}}", &object_path, &interfaces)) {
        GVariant *adapter = g_variant_lookup_value(interfaces, "org.bluez.Adapter1", NULL);
        if (adapter != NULL) {
            adapter_path = g_strdup(object_path);
            g_variant_unref(adapter);
            g_variant_unref(interfaces);
            break;
        }
        g_variant_unref(interfaces);
    }
    g_variant_iter_free(object_iter);
    g_variant_unref(objects);

    return adapter_path;
}


/*sudo ./실행명 으로 실행*/
/*동글 자동으로 절전모드됨 -> echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control 설정*/
int main()
{
    setlocale(LC_ALL,"");

    set_socket();

    GError *err = NULL; /*save err when occured*/

    /*1. system bus connect*/
    conn = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);

    if (conn == NULL)
    {
        fprintf(
            stderr,
            "System bus connection failed: %s\n",
            err ? err->message : "unknown error"
        );

        if (err) g_error_free(err);
        return 1;
    }

    gchar *adapter_path = find_adapter_path(conn);

    if (adapter_path == NULL)
    {
        fprintf(
            stderr,
            "Bluetooth adapter not found. Check USB passthrough, bluetooth service, and rfkill.\n"
        );

        g_object_unref(conn);
        conn = NULL;
        return 1;
    }

    fprintf(stdout, "BT adapter path: %s\n", adapter_path);

    /*2. signal 수신 등록 (StartDiscovery 전에 등록해야 signal 놓치지 않음)*/
    g_dbus_connection_signal_subscribe(conn,"org.bluez",                         /*Bluez의 signal 만 받음*/
                                        "org.freedesktop.DBus.ObjectManager",   /*Obj manager 인터페이스*/
                                        "InterfacesAdded",                      /*signal 이름*/
                                        "/",                                    /*root 하위 경로 전부*/
                                        NULL,
                                        G_DBUS_SIGNAL_FLAGS_NONE,
                                        on_interfaces_added,NULL,NULL);         /*callback function*/
    g_dbus_connection_signal_subscribe(conn,"org.bluez",
                                        "org.freedesktop.DBus.Properties",      /*properties 인터페이스*/
                                        "PropertiesChanged",
                                        NULL,                                   /*모든 경로 (기기마다 경로 다름)*/
                                        NULL,
                                        G_DBUS_SIGNAL_FLAGS_NONE,
                                        on_properties_changed,NULL,NULL);
    g_dbus_connection_signal_subscribe(conn,"org.bluez",
                                        "org.freedesktop.DBus.ObjectManager",
                                        "InterfacesRemoved",
                                        "/",
                                        NULL,
                                        G_DBUS_SIGNAL_FLAGS_NONE,
                                        on_interfaces_removed,NULL,NULL);


    /* rssi 변화 없어도 advertising 패킷 올  때마다 CHG 전송*/
    GVariant *filter = g_variant_new_parsed(
    "{'Transport': <'auto'>, 'DuplicateData': <true>}");

    g_dbus_connection_call_sync(conn,
        "org.bluez", adapter_path,
        "org.bluez.Adapter1",
        "SetDiscoveryFilter",
        g_variant_new_tuple(&filter, 1),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1, NULL, &err);

    if(err) {
        fprintf(stderr, "SetDiscoveryFilter failed: %s\n", err->message);
        g_clear_error(&err);
    }

    /*캐싱 목록은 RSSI 0 으로 떠서 의미 x*/

    /*3. StartDiscovery 호출*/
    g_dbus_connection_call_sync(conn,"org.bluez",               /*service name*/
                                        adapter_path,           /*adapter path*/
                                        "org.bluez.Adapter1",   /*interface*/
                                        "StartDiscovery",       /*method*/
                                        NULL,                   /*입력 인자 없음*/
                                        NULL,                   /*반환 값 타입 없음*/
                                        G_DBUS_CALL_FLAGS_NONE,
                                        -1,                     /*타임아웃 (-1==default)*/
                                        NULL,                   /*취소 기능 불필요*/
                                        &err);                  /*에러 담는*/


    if(err) /*when StartDiscovery failed*/
    {
        fprintf(stdout,"StartDiscovery failed : %s\n",err->message);
        g_error_free(err);
        g_free(adapter_path);
        g_object_unref(conn);
        return 1;
    }


        /* 모니터링 설정 */
    initscr(); noecho();

    /*timer settings*/
    g_timeout_add_seconds(10,on_timer,NULL);

   /*4. 대기*/
   g_main_loop_run(g_main_loop_new(NULL,FALSE)); /*구독 해둔 설정들 기반으로 알아서 loop돎.*/
   endwin();

   g_free(adapter_path);
   g_object_unref(conn);


   return 0;

}
// 루프 코드 자체는 한 줄도 안 짰습니다. 짠 건 "소스 등록"뿐.
//
// **구조**: `GMainLoop`은 범용 엔진 — 뭐가 등록됐는지 모르고 그냥 "context 안에 있는 소스들 prepare/poll/check/dispatch" 반복만 함. 이 4단계 로직은 GLib 라이브러리 코드, 내용 무관하게 항상 동일.
//
// **내가 한 일**: `g_dbus_connection_signal_subscribe()`, `g_timeout_add_seconds()` 호출 — 이 함수들이 내부적으로 **GSource 객체**를 만들어서 default `GMainContext`에 등록(add)함.
// - signal_subscribe → "D-Bus 연결 fd 감시, 데이터 오면 이 콜백 호출"이라는 GSource 추가
// - timeout_add_seconds → "10초마다 만료, 만료되면 이 콜백 호출"이라는 GSource 추가
//
// 즉 `g_main_loop_run()` 호출 시점엔 이미 context 안에 GSource 2종류(fd 감시용, 타이머용)가 들어있는 상태. 루프는 이 리스트를 매 iteration마다 순회하면서 "준비됐냐?" 확인하고 준비된 놈만 dispatch.
//
// **비유**: 루프 = poll() 도는 빈 엔진. 등록 함수들 = 엔진에 "이 조건되면 이거 실행해" 플러그 꽂는 것. 플러그 안 꽂으면 루프는 그냥 영원히 깨어날 일 없이 블로킹만 함(아무 fd도 timer도 없으면 deadlock 상태).
