#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(?ë¥´ê¸?, snprintf(?¤íŠ¸ë§?ë§Œë“¤ê¸?*/
#include <errno.h>

#include <ctype.h> /* isalpha (ANSI?œê±°??*/

/*?Œì¼“??/
#include <sys/socket.h> /*?Œì¼“ ?µì‹ */
#include <sys/un.h> /*Unix Domain socket(host ?´ë? ?„ë¡œ?¸ìŠ¤ ê°??µì‹ ?? ì£¼ì†Œ êµ¬ì¡°ì²??•ì˜??/
#include <unistd.h> /*fd ?´ì œ, ?Œì¼“ ?Œì¼ ?? œ close,unlink*/

#include <libgen.h> /*path ì¡°ì‘???¬ì?, dirname*/
#include <sys/stat.h> /*mkdir */

#include "caafs_socket.h" /*socket headers and name*/
#include "caafs_struct.h" /*Wifi*/

/*ë¸”ë£¨?¬ìŠ¤ ??*/
#include <glib.h> /*?•ì¥ ë²„ì „ libc*/
#include <gio/gio.h> /*io ê´€??/

/* ?”ë©´ ì¶œë ¥ */
#include <ncurses.h>

/*?ìƒ‰ ë°??€?¥ìš©*/

#define MAX_DEVICE 256
#define EXPIRE_SEC 30
#define RSSI_THRESHOLD -80



//ì£¼ë? bt ?¥ì¹˜??ê´€??ë³€??
BTDevice table[256] = {0,};
int table_size = 0;

//?°ê²°??bt ?¥ì¹˜??ê´€??ë³€??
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

    /* ê²½ë¡œ ?ì„±*/
    fprintf(stdout,"BT sock_path: %s\n",AGGREGATOR_SOCKET);

    /*?Œì¼“ ë§Œë“¤ê¸?/
    /*sock_fd setting*/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0);

    /*ëª©ì ì§€ ?¤ì •*/
    addr.sun_family = AF_UNIX; /*Unix domain socket?„ì„ ëª…ì‹œ*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;
}

int send_top20() /*MAX_BT_DEVICE ê°’ì´ 20 ?´ë©´ 20ê°?/
{
    /*set sock ?ˆë˜?ˆìœ¼ë©?ì·¨ì†Œ*/
    if(aggregator_sock_fd == -1)
    {
        return -1;
    }

    /*?„ë‹¬ ??êµ¬ì¡°ì²??ì„±,  ê°??¸íŒ…*/
    DGRAM_Event dgram;
    memset(&dgram, 0, sizeof(dgram));
    dgram.type = BT;
    memcpy(&dgram.data,table,sizeof(BTDevice)*MAX_BT_DEVICE); /*ëª©ë¡?ì„œ MAX_BT_DEVICE ê°?ë³µì‚¬?´ê°*/


    /*?„ì†¡ ë©”ì„¸ì§€ ?‘ì„± ë°??„ì†¡*/
    int sock_send_ret = sendto(aggregator_sock_fd, &dgram,sizeof(DGRAM_Event),0,(struct sockaddr*)&addr,sizeof(addr));

    if (sock_send_ret < 0)
    {
        switch (errno)
        {
            case ENOENT:      // ?Œì¼“ ?Œì¼ ?†ìŒ (ëª¨ë‹ˆ???„ì§ ????
                fprintf(stderr, "sendto: ëª¨ë‹ˆ???Œì¼“ ?†ìŒ\n");
                break;
            case ECONNREFUSED: // ëª¨ë‹ˆ??ì£½ì–´?ˆìŒ
                fprintf(stderr, "sendto: ëª¨ë‹ˆ???°ê²° ê±°ë?\n");
                break;
            case EMSGSIZE:    // ë©”ì‹œì§€ ?ˆë¬´ ??
                fprintf(stderr, "sendto: ë©”ì‹œì§€ ?¬ê¸° ì´ˆê³¼\n");
                break;
            default:
                fprintf(stderr, "sendto ?¤íŒ¨: %s\n", strerror(errno));
                break;
        }

        return -1;
    }

    return 0;
}

int send_connected()
{
    if(aggregator_sock_fd == -1) return -1;

    /* ë¹??¬ë¡¯ ëª…í™•??(Aggregatorê°€ mac[0]=='\0'ë¡????ë‹¨) */
    for(int i=connected_size;i<MAX_CONNECTED_BT;i++)
        connected[i].mac[0] = '\0';

    DGRAM_Event dgram;
    memset(&dgram, 0, sizeof(dgram));
    dgram.type = CONNECTED_BT;
    memcpy(dgram.data.connected_bt, connected, sizeof(BTDevice)*MAX_CONNECTED_BT);

    int ret = sendto(aggregator_sock_fd, &dgram, sizeof(DGRAM_Event), 0,(struct sockaddr*)&addr, sizeof(addr));
    if(ret < 0){ fprintf(stderr,"send_connected ?¤íŒ¨: %s\n", strerror(errno)); return -1; }

    return 0;
}

/*============================================================================ */

void update_device(const gchar * mac, gint16 rssi, const gchar *name)
{
    /* RSSI ?„ê³„ê°?ë¯¸ë§Œ?´ë©´ ë¬´ì‹œ */
    if (rssi == 0 || rssi == 127) return;
    if (rssi < RSSI_THRESHOLD) return;

    /*ê¸°ì¡´ ?ìƒ‰*/
    for (size_t i = 0; i < table_size; i++)
    {
        if(strcmp(table[i].mac,mac)==0)
        {
            table[i].rssi = rssi;
            table[i].last_seen = time(NULL);
            if(name) snprintf(table[i].name, sizeof(table[i].name), "%s", name);  // ê°±ì‹ 
            return;
        }
    }

    /*? ê·œ ?¥ì¹˜?¼ë©´ */

    if(table_size<MAX_DEVICE)
    {
        snprintf(table[table_size].mac,sizeof(table[0].mac),"%s",mac);
        table[table_size].rssi = rssi;
        table[table_size].last_seen = time(NULL);
        if(name) snprintf(table[table_size].name, sizeof(table[0].name), "%s", name);  // ì¶”ê?
        else table[table_size].name[0] = '\0';
        table_size++;
    }
}

void remove_device(const gchar *mac)
{
    for (int i = 0; i < table_size; i++) {
        if (strcmp(table[i].mac, mac) == 0) {
            /* ë§ˆì?ë§??ì†Œë¡???–´?°ê³  size ê°ì†Œ */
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
    return db->rssi - da->rssi; /* ?´ë¦¼ì°¨ìˆœ */
}

/*============================== TIMER =========================*/

gboolean on_timer(gpointer user_data)
{
    time_t now = time(NULL);

    /* 1. ë§Œë£Œ ?œê±° */
    for (int i = 0; i < table_size; ) {
        if (now - table[i].last_seen > EXPIRE_SEC) {
            table[i] = table[table_size - 1];
            table_size--;
        } else {
            i++;
        }
    }

    /* 2. RSSI ?´ë¦¼ì°¨ìˆœ ?•ë ¬ */
    qsort(table, table_size, sizeof(BTDevice), compare_rssi);

    erase(); /*ëª¨ë‹ˆ?°ë§ ?”ë©´ ë¹„ìš°ê¸?/

    /* ê¸°í? ì¶œë ¥*/
    struct tm *t = localtime(&(time_t){time(NULL)});
    mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d", t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);

    /* 3. top 20 ì¶œë ¥ */

    int top = table_size < 20 ? table_size : 20;
    mvprintw(1,0,"==================== top %d ====================\n", top);
    for (int i = 0; i < top; i++)
    {
        mvprintw(i+2,0, "%d. [%s] MAC: %s, RSSI: %d dBm, last seen: %lld",i + 1, table[i].name, table[i].mac, table[i].rssi,table[i].last_seen);
    }
    mvprintw(top+2,0,"================================================\n", top);


    /* 4. ?°ê²°??bt ?¥ì¹˜ ì¶œë ¥ (8ê°?*/
    scan_connected();   /* connected[] ê°±ì‹  */

    mvprintw(top+4,0,"============ CONNECTED BT (%d) ============", connected_size);
    for(int i=0;i<connected_size;i++)
    {
        mvprintw(top+5+i,0,"CONN. [%s] MAC: %s, last seen: %lld", connected[i].name, connected[i].mac, connected[i].last_seen);
    }

    refresh();/*ëª¨ë‹ˆ?°ë§ ?”ë©´ ?ˆë¡œê³ ì¹¨*/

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
// /org/bluez/hci1/dev_54_44_A3_EB_CF_75 ??54:44:A3:EB:CF:75
void extract_mac(const gchar *object_path, gchar *mac, gsize mac_size)
{
    const gchar *dev = strrchr(object_path, '/');
    /*?†ë‹¤ë©? ëª»ì°¾?˜ë‹¤ë©?/
    if (!dev || strncmp(dev + 1, "dev_", 4) != 0) {
        snprintf(mac, mac_size, "unknown");
        return;
    }
    const gchar *p = dev + 5; // "dev_" ê±´ë„ˆ?€
    snprintf(mac, mac_size,
        "%c%c:%c%c:%c%c:%c%c:%c%c:%c%c",
        p[0],p[1], p[3],p[4], p[6],p[7],
        p[9],p[10], p[12],p[13], p[15],p[16]);
}

/* ?°ê²°??BT ?¥ì¹˜ ì¡°íšŒ */
/* Discovery(ì£¼ë? ?¤ìº”)?€ ë³„ê°œ ê²½ë¡œ.
   ?´ë? BlueZ???±ë¡Â·?°ê²°???¥ì¹˜ë¥?GetManagedObjectsë¡?ì§ì ‘ ì§ˆì˜?œë‹¤.
   ë°˜í™˜ êµ¬ì¡° a{oa{sa{sv}}}:
     o        ??ê°ì²´ ê²½ë¡œ (/org/bluez/hci1/dev_XX_XX...)
     a{sv}    ???¸í„°?˜ì´?¤ë³„ ?„ë¡œ?¼í‹° (org.bluez.Device1: {Connected, Name...})
   ??ì¤?Device1 ?¸í„°?˜ì´?¤ê? ?ˆê³  Connected==true??ê²ƒë§Œ connected[]???´ëŠ”?? */
void scan_connected()
{
    GError *err = NULL;

    /* 1. BlueZ???±ë¡???„ì²´ ê°ì²´ ëª©ë¡ ?”ì²­.
       ë°˜í™˜ ?€?…ì„ ëª…ì‹œ(a{oa{sa{sv}}})?´ì•¼ ?Œì‹±???ˆì „?˜ë‹¤. */
    GVariant *reply = g_dbus_connection_call_sync(conn,
        "org.bluez", "/",                              /* ?œë¹„?? root ê²½ë¡œ */
        "org.freedesktop.DBus.ObjectManager",          /* ?¸í„°?˜ì´??*/
        "GetManagedObjects",                           /* ë©”ì„œ??*/
        NULL, G_VARIANT_TYPE("(a{oa{sa{sv}}})"),       /* ?…ë ¥ ?†ìŒ, ë°˜í™˜ ?€??*/
        G_DBUS_CALL_FLAGS_NONE, -1, NULL, &err);

    if(err){ g_error_free(err); return; }              /* ?¤íŒ¨ ???´ì „ ëª©ë¡ ? ì??˜ê³  ì¢…ë£Œ */

    connected_size = 0;                                /* ë§¤ë²ˆ ?ˆë¡œ ì±„ìš´??*/

    /* 2. ?œí”Œ ê»ë°ê¸?ë²—ê²¨ ê°ì²´ ë°°ì—´ë§?êº¼ë‚´ê¸?*/
    GVariant *objs;
    g_variant_get(reply, "(@a{oa{sa{sv}}})", &objs);

    GVariantIter it;
    const gchar *path;                                 /* ê°ì²´ ê²½ë¡œ */
    GVariant *ifaces;                                  /* ê·?ê°ì²´???¸í„°?˜ì´???•ì…”?ˆë¦¬ */
    g_variant_iter_init(&it, objs);

    /* 3. ê°ì²´ë§ˆë‹¤ ?œíšŒ */
    while(g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &ifaces))
    {
        /* ??ê°ì²´ê°€ org.bluez.Device1 ?¸í„°?˜ì´?¤ë? ê°–ëŠ”ê°€? (?„ë‹ˆë©??´ëŒ‘??????ê±´ë„ˆ?€) */
        GVariant *dev = g_variant_lookup_value(ifaces, "org.bluez.Device1", NULL);

        if(dev)
        {
            /* Connected ?„ë¡œ?¼í‹° == true ?¸ì? ?•ì¸ */
            gboolean c = FALSE;
            GVariant *cv = g_variant_lookup_value(dev, "Connected", NULL);
            if(cv){ c = g_variant_get_boolean(cv); g_variant_unref(cv); }

            /* ?°ê²°???¥ì¹˜ë§?ë°°ì—´???´ê¸° (ìµœë? MAX_CONNECTED_BTê°? */
            if(c && connected_size < MAX_CONNECTED_BT)
            {
                extract_mac(path, connected[connected_size].mac,sizeof(connected[0].mac));  /* ê²½ë¡œ ??MAC ë³€??(ê¸°ì¡´ ?¨ìˆ˜ ?¬ì‚¬?? */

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
                connected[connected_size].rssi = 0;     /* ?°ê²°?¥ì¹˜??RSSI ?˜ë? ?†ìŒ */
                connected_size++;
            }
            g_variant_unref(dev);
        }
        g_variant_unref(ifaces);                        /* ê°ì²´ë§ˆë‹¤ ?´ì œ (ë©”ëª¨ë¦??„ìˆ˜ ë°©ì?) */
    }

    /* 4. ?•ë¦¬ */
    g_variant_unref(objs);
    g_variant_unref(reply);
}


void on_interfaces_added(GDBusConnection*conn,const gchar *sender, const gchar *object_path,
    const gchar *iface, const gchar *sig_name,GVariant *params,gpointer user_data)
    /*DBUS ?°ê²° ê°ì²´, signal ?¡ì‹ ì¸?"org.bluez"), ê¸°ê¸° ê²½ë¡œ("/org/bluez/hci1/dev_AA_BB..."),
    ?¸í„°?˜ì´??ëª?, signal?´ë¦„("interfacesAdded"), ?¤ì œ ?°ì´??Mac,Rssi ??, ?¬ìš©???°ì´??/
{
    struct tm *t = localtime(&(time_t){time(NULL)});
    mvprintw(0, 0, "%02d-%02d %02d:%02d:%02d", t->tm_mon+1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
    mvprintw(0,30,"  BT event%.*s", tick%20, "|||||||||||||||||||||||||||||||");
    tick++;
    refresh();


    const gchar *path;
    GVariant *iface_dict;

    /*1. object path, interface ?•ì…”?ˆë¦¬ ë¶„ë¦¬*/
    g_variant_get(params,"(o@a{sa{sv}})",&path,&iface_dict);

    /*2. org.bluez.Device1 êº¼ë‚´ê¸?/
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

    /* Alias ì¶”ì¶œ (Nameê³??¬ë¦¬ ??ƒ ê°??ˆìŒ) */
    gchar name[64] = {0};
    GVariant *name_v = g_variant_lookup_value(device, "Alias", NULL);
    if(name_v)
    {
        snprintf(name, sizeof(name), "%s", g_variant_get_string(name_v, NULL));
        g_variant_unref(name_v);
    }

    update_device(mac, rssi, name);   // name ì¶”ê?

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

    /* params êµ¬ì¡°: (s, a{sv}, as)
       s     ??ë³€ê²½ëœ ?¸í„°?˜ì´?¤ëª… ("org.bluez.Device1" ??
       a{sv} ??ë³€ê²½ëœ ?„ë¡œ?¼í‹° ?•ì…”?ˆë¦¬ {"RSSI": <int16 -62>, ...}
       as    ??ë¬´íš¨?”ëœ ?„ë¡œ?¼í‹° ëª©ë¡ (?¬ìš© ???? */
    g_variant_get(params, "(&s@a{sv}@as)", &iface_name, &changed, NULL); /*s,@, a{sv} ,@,asë¥?ê°???ë³€?˜ì— ?€??*/

    /* org.bluez.Device1 ???„ë‹ˆë©?ë¸”ë£¨?¬ìŠ¤ ê¸°ê¸° ë³€ê²??„ë‹˜ ??ë¬´ì‹œ */
    if (g_strcmp0(iface_name, "org.bluez.Device1") != 0) {
        g_variant_unref(changed);
        return;
    }

    /* RSSI ?¤ê? ë³€ê²½ë?”ì? ?•ì¸ */
    GVariant *rssi_v = g_variant_lookup_value(changed, "RSSI", NULL);
    if (rssi_v) {
        /* object_path?ì„œ MAC ì¶”ì¶œ */
        gchar mac[18] = {0};
        extract_mac(object_path, mac, sizeof(mac));

        gint16 rssi = g_variant_get_int16(rssi_v);

        gchar name[64] = {0};
        GVariant *name_v = g_variant_lookup_value(changed, "Alias", NULL);
        if(name_v)
        {
            snprintf(name, sizeof(name), "%s", g_variant_get_string(name_v, NULL));
            g_variant_unref(name_v);
        }

        update_device(mac, rssi, name[0] ? name : NULL);  // ?†ìœ¼ë©?NULL(ê¸°ì¡´ê°?? ì?)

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

    /*ê°ì²´???¬ëŸ¬ ?¸í„°?˜ì´?¤ë“¤ ì¤?org.bluez.Device1 ?¬í•¨ ?¬ë? ?•ì¸*/
    gsize len = g_variant_n_children(ifaces);
    for (gsize i = 0; i < len; i++)
    {
        /* ë°°ì—´?ì„œ GVariant ?˜ë‚˜ êº¼ë‚´ê¸?/
        GVariant *item = g_variant_get_child_value(ifaces, i);
        /*GV ?ì„œ ë¬¸ì??êº¼ë‚´ê¸?/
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


/*sudo ./?¤í–‰ëª??¼ë¡œ ?¤í–‰*/
/*?™ê? ?ë™?¼ë¡œ ?ˆì „ëª¨ë“œ??-> echo 'on' | sudo tee /sys/bus/usb/devices/usb1/power/control ?¤ì •*/
int main()
{
    setlocale(LC_ALL,"");

    set_socket();

    GError *err = NULL; /*save err when occured*/

    /*1. system bus connect*/
    conn = g_bus_get_sync(G_BUS_TYPE_SYSTEM,NULL,&err);

    /*2. signal ?˜ì‹  ?±ë¡ (StartDiscovery ?„ì— ?±ë¡?´ì•¼ signal ?“ì¹˜ì§€ ?ŠìŒ)*/
    g_dbus_connection_signal_subscribe(conn,"org.bluez",                         /*Bluez??signal ë§?ë°›ìŒ*/
                                        "org.freedesktop.DBus.ObjectManager",   /*Obj manager ?¸í„°?˜ì´??/
                                        "InterfacesAdded",                      /*signal ?´ë¦„*/
                                        "/",                                    /*root ?˜ìœ„ ê²½ë¡œ ?„ë?*/
                                        NULL,
                                        G_DBUS_SIGNAL_FLAGS_NONE,
                                        on_interfaces_added,NULL,NULL);         /*callback function*/
    g_dbus_connection_signal_subscribe(conn,"org.bluez",
                                        "org.freedesktop.DBus.Properties",      /*properties ?¸í„°?˜ì´??/
                                        "PropertiesChanged",
                                        NULL,                                   /*ëª¨ë“  ê²½ë¡œ (ê¸°ê¸°ë§ˆë‹¤ ê²½ë¡œ ?¤ë¦„)*/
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


    /* rssi ë³€???†ì–´??advertising ?¨í‚· ?? ?Œë§ˆ??CHG ?„ì†¡*/
    GVariant *filter = g_variant_new_parsed(
    "{'Transport': <'auto'>, 'DuplicateData': <true>}");

    g_dbus_connection_call_sync(conn,
        "org.bluez", "/org/bluez/hci1",
        "org.bluez.Adapter1",
        "SetDiscoveryFilter",
        g_variant_new_tuple(&filter, 1),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1, NULL, &err);


    /*ìºì‹± ëª©ë¡?€ RSSI 0 ?¼ë¡œ ? ì„œ ?˜ë? x*/

    /*3. StartDiscovery ?¸ì¶œ*/
    g_dbus_connection_call_sync(conn,"org.bluez",               /*service name*/
                                        "/org/bluez/hci1",      /*adapter path*/
                                        "org.bluez.Adapter1",   /*interface*/
                                        "StartDiscovery",       /*method*/
                                        NULL,                   /*?…ë ¥ ?¸ì ?†ìŒ*/
                                        NULL,                   /*ë°˜í™˜ ê°??€???†ìŒ*/
                                        G_DBUS_CALL_FLAGS_NONE,
                                        -1,                     /*?€?„ì•„??(-1==default)*/
                                        NULL,                   /*ì·¨ì†Œ ê¸°ëŠ¥ ë¶ˆí•„??/
                                        &err);                  /*?ëŸ¬ ?´ëŠ”*/


    if(err) /*when StartDiscovery failed*/
    {
        fprintf(stdout,"StartDiscovery failed : %s\n",err->message);
        return 1;
    }


        /* ëª¨ë‹ˆ?°ë§ ?¤ì • */
    initscr(); noecho();

    /*timer settings*/
    g_timeout_add_seconds(10,on_timer,NULL);

   /*4. ?€ê¸?/
   g_main_loop_run(g_main_loop_new(NULL,FALSE)); /*êµ¬ë… ?´ë‘” ?¤ì •??ê¸°ë°˜?¼ë¡œ ?Œì•„??loop??*/
   endwin();


   return 0;

}
// ë£¨í”„ ì½”ë“œ ?ì²´????ì¤„ë„ ??ì§°ìŠµ?ˆë‹¤. ì§?ê±?"?ŒìŠ¤ ?±ë¡"ë¿?
//
// **êµ¬ì¡°**: `GMainLoop`?€ ë²”ìš© ?”ì§„ ??ë­ê? ?±ë¡?ëŠ”ì§€ ëª¨ë¥´ê³?ê·¸ëƒ¥ "context ?ˆì— ?ˆëŠ” ?ŒìŠ¤??prepare/poll/check/dispatch" ë°˜ë³µë§??? ??4?¨ê³„ ë¡œì§?€ GLib ?¼ì´ë¸ŒëŸ¬ë¦?ì½”ë“œ, ?´ìš© ë¬´ê??˜ê²Œ ??ƒ ?™ì¼.
//
// **?´ê? ????*: `g_dbus_connection_signal_subscribe()`, `g_timeout_add_seconds()` ?¸ì¶œ ?????¨ìˆ˜?¤ì´ ?´ë??ìœ¼ë¡?**GSource ê°ì²´**ë¥?ë§Œë“¤?´ì„œ default `GMainContext`???±ë¡(add)??
// - signal_subscribe ??"D-Bus ?°ê²° fd ê°ì‹œ, ?°ì´???¤ë©´ ??ì½œë°± ?¸ì¶œ"?´ë¼??GSource ì¶”ê?
// - timeout_add_seconds ??"10ì´ˆë§ˆ??ë§Œë£Œ, ë§Œë£Œ?˜ë©´ ??ì½œë°± ?¸ì¶œ"?´ë¼??GSource ì¶”ê?
//
// ì¦?`g_main_loop_run()` ?¸ì¶œ ?œì ???´ë? context ?ˆì— GSource 2ì¢…ë¥˜(fd ê°ì‹œ?? ?€?´ë¨¸??ê°€ ?¤ì–´?ˆëŠ” ?íƒœ. ë£¨í”„????ë¦¬ìŠ¤?¸ë? ë§?iterationë§ˆë‹¤ ?œíšŒ?˜ë©´??"ì¤€ë¹„ë??" ?•ì¸?˜ê³  ì¤€ë¹„ëœ ?ˆë§Œ dispatch.
//
// **ë¹„ìœ **: ë£¨í”„ = poll() ?„ëŠ” ë¹??”ì§„. ?±ë¡ ?¨ìˆ˜??= ?”ì§„??"??ì¡°ê±´?˜ë©´ ?´ê±° ?¤í–‰?? ?ŒëŸ¬ê·?ê½‚ëŠ” ê²? ?ŒëŸ¬ê·???ê½‚ìœ¼ë©?ë£¨í”„??ê·¸ëƒ¥ ?ì›??ê¹¨ì–´?????†ì´ ë¸”ë¡œ?¹ë§Œ ???„ë¬´ fd??timer???†ìœ¼ë©?deadlock ?íƒœ).
