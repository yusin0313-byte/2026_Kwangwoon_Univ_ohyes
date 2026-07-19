#include <stdio.h>
#include <stdlib.h>
#include <string.h> /*strrchr(?ë¥´ê¸?, snprintf(?¤íŠ¸ë§?ë§Œë“¤ê¸?*/
#include <errno.h>
#include <ctype.h>  /* isalpha (ANSI?œê±°??*/
#include <time.h>   /* localtime, time */
#include <stdint.h> /* uint64_t */

#include "caafs_socket.h" /*socket headers and name*/
#include "caafs_struct.h" /*Wifi, Gateway*/

#include <ncurses.h> /*ëª¨ë‹ˆ?°ë§??ì¶œë ¥*/
#include <dirent.h>
#include <libudev.h>


/*============================ socket =============================*/
/* socket for sending data*/
int aggregator_sock_fd = -1;
struct sockaddr_un addr;

/* set_socket: Aggregatorë¡??„ì†¡??? ë‹‰??DGRAM ?Œì¼“ ?ì„±.
 *   ?¸ì: ?†ìŒ.
 *   ë°˜í™˜: ?±ê³µ 0, ?¤íŒ¨ -1.
 */
int set_socket()
{
    fprintf(stdout,"Device detector's set_socket()\n");
    fprintf(stdout,"Device sock_path: %s\n",AGGREGATOR_SOCKET);

    /*?Œì¼“ ë§Œë“¤ê¸?/
    aggregator_sock_fd = socket(AF_UNIX,SOCK_DGRAM,0);
    if (aggregator_sock_fd < 0) return -1;   // ?ì„± ?¤íŒ¨

    /*ëª©ì ì§€ ?¤ì •*/
    addr.sun_family = AF_UNIX;               /*Unix domain socket?„ì„ ëª…ì‹œ*/
    strcpy(addr.sun_path,AGGREGATOR_SOCKET); /*set socket path*/
    return 0;                                // ?±ê³µ
}


/*============================================================ Dev ===================================================*/
typedef struct
{
    char syspath[256];   // remove ë§¤ì¹­?? ?´ë? ?„ìš© (?„ì†¡ ????
    DeviceInfo info;    //?„ë‹¬ ???°ì´??ëª¨ìŒ
} DevEntry;

DevEntry dev_table[DEVICE_MAX]; //remove ???¥ì¹˜ ?Œì•… ??ë°°ì—´ + ?„ë‹¬??DeviceInfo
int dev_table_count = 0;


void send_table(void)
{
    DGRAM_Event ev;
    memset(&ev,0,sizeof(ev));

    ev.type= DEVICE;

    ev.data.Devices.count = dev_table_count;


    for (int i = 0; i < dev_table_count; i++)
    {
        ev.data.Devices.list[i] = dev_table[i].info;
    }

    sendto(aggregator_sock_fd, &ev, sizeof(ev),0,(struct sockaddr*)&addr, sizeof addr);

}

// dedup: ?´ë? ?ˆìœ¼ë©??¸ë±?? ?†ìœ¼ë©?-1. ?¥ì¹˜ ?˜ë‚˜?¸ë° ì¤‘ë³µ ?…ë ¥ ?˜ëŠ” ì¼€?´ìŠ¤ ?œê±°.
int find_dup(const char *sub, const char *model, const char *serial,const char* name)
{
    for (int i = 0; i < dev_table_count; i++)
    {
        if (strcmp(dev_table[i].info.subsystem, sub)) continue;

        if (!strcmp(sub, "input"))
        {
            // role + name?¼ë¡œ dedup (ê°™ì? ?¥ì¹˜??event ?¤ë°œë§??©ì¹¨)
            if (!strcmp(dev_table[i].info.model, model) && !strcmp(dev_table[i].info.name, name)) return i;
        }
        else if (!strcmp(sub, "drm"))
        {
            // drm: dedup ????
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
    if (find_dup(sub, model, serial,name) >= 0) return;      // ì¤‘ë³µ ??ë¬´ì‹œ

    if (dev_table_count >= DEVICE_MAX) return;           // ê½‰ì°¸ ê°€??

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
            dev_table[i] = dev_table[dev_table_count - 1]; // ë§ˆì?ë§‰ìœ¼ë¡???³  ì¶•ì†Œ (BT ë°©ì‹)
            dev_table_count--;
            return;
        }
    }
}

void dev_table_remove_by_role(const char *sub, const char *model, const char* name) {
    for (int i = 0; i < dev_table_count; i++)
    {
        //?œë¸Œ ?œìŠ¤?? ëª¨ë¸ ëª? ?´ë¦„ ?¼ì¹˜ ???œê±°
        if (!strcmp(dev_table[i].info.subsystem, sub)&& !strcmp(dev_table[i].info.model, model)&& !strcmp(dev_table[i].info.name, name))
        {      // name??ë¹„êµ
            dev_table[i] = dev_table[dev_table_count-1];
            dev_table_count--;
            return;
        }
    }
}


/*?¥ì¹˜???ì„¸???•ë³´ ì¶”ì¶œ*/
void extract_id(struct udev_device *d, char* model, char* serial, char* name)
{
    const char *sub = udev_device_get_subsystem(d); //-> usb/block/drm/input/sound

    /*?œë¸Œ ?œìŠ¤???°ë¼??ì¶”ì¶œ ?•ë³´ ?¬ë¼ì§?/

    // ===== usb: libudev ê°€ /sys/.../idVendor?±ì˜ ê²½ë¡œ?ì„œ ?½ì–´??(idVendor/idProduct/serial) =====
    if (!strcmp(sub, "usb")) {// sysattr ?¨ìˆ˜ë¡??½ì–´??
        const char *ven = udev_device_get_sysattr_value(d, "idVendor"); //?œì¡°??16ì§„ìˆ˜ 4?ë¦¬
        const char *pro = udev_device_get_sysattr_value(d, "idProduct");//?¥ì¹˜ id 16ì§„ìˆ˜ 4?ë¦¬
        const char *vname = udev_device_get_property_value(d,"ID_VENDOR");      // "Generic"
        const char *mname = udev_device_get_property_value(d,"ID_MODEL");       // "Mass_Storage"
        const char *ser  = udev_device_get_property_value(d,"ID_SERIAL_SHORT");// "A210060E"


        // s = udev_device_get_sysattr_value(d, "serial");

        snprintf(model, 64, "%s:%s", ven?ven:"NULL", pro?pro:"NULL");
        snprintf(name, 64, "%s %s", vname?vname:"NULL", mname?mname:"NULL");
        snprintf(serial, 64, "%s", ser?ser:"NULL");
        return;
    }


    // ===== drm: statusë§?(EDID ?Œì‹± skip, VM??ë¶ˆê?) =====
    if (!strcmp(sub, "drm")) {// ëª¨ë‹ˆ?°ì? gpuê´€???•ë³´??statusë§?(VM?´ë¼??
        const char* s = udev_device_get_sysattr_value(d, "status");   // connected/disconnected

        snprintf(model, 64, "NULL"); // ëª¨ë¸ ?ë³„ ????
        snprintf(name,   64, "%s", udev_device_get_sysname(d));      // "ì»¤ë„¥???´ë¦„?"
        snprintf(serial, 64, "%s", s?s:"NULL"); // serial ì¹¸ì— status ?¸ë²•?¼ë¡œ ?£ê¸°

        return;
    }

    // ===== input: roleë§?(mouse/keyboard ? ë¬´), ??ë§ˆëŠ” ?œë¦¬???†ë‹¤ê³??˜ëŠ”???°ë¼??? ë¬´ë§??ë‹¨ (ì»´ë‹¹ ?¤ë§ˆ 1ê°œì”©ë§??°ëŠ”ê²??¼ë°˜?ì´?ˆê¹Œ)  =====
    if (!strcmp(sub, "input")) {
        const char *is_m = udev_device_get_property_value(d, "ID_INPUT_MOUSE");
        const char *is_k = udev_device_get_property_value(d, "ID_INPUT_KEYBOARD");
        const char *vname = udev_device_get_property_value(d,"ID_VENDOR");   // "Telink"
        const char *mname = udev_device_get_property_value(d,"ID_MODEL");    // "Wireless_Receiver"

        if (is_m)      snprintf(model, 64, "mouse");
        else if (is_k) snprintf(model, 64, "keyboard");
        else           snprintf(model, 64, "other");   // ?„ì›ë²„íŠ¼ ?????˜ì¤‘ ë²„ë¦¼

        snprintf(name, 64, "%s %s", vname?vname:"NULL", mname?mname:"NULL");
        snprintf(serial, 64, "NULL");                      // input serial ë¬´ì˜ë¯?
        return;
    }


    // ===== block/input/sound: libudev ?ì„œ ê°€ê³µí•œ ê°?ê°€?¸ì˜´(==property ê²½ë¡œ ê³µí†µ) =====
    const char *vnam = udev_device_get_property_value(d,"ID_VENDOR");
    const char *mnam = udev_device_get_property_value(d,"ID_MODEL");
    const char *ser  = udev_device_get_property_value(d,"ID_SERIAL_SHORT");
    snprintf(name,   64, "%s %s", vnam?vnam:"NULL", mnam?mnam:"NULL");
    snprintf(model,  64, "%s", mnam?mnam:"NULL");
    snprintf(serial, 64, "%s", ser?ser:"NULL");

    return;
}

int keep_device(struct udev_device *d) { //ì¶”ê??ì¸ ?„í„°ë§? ?„ìš”???¥ì¹˜ë§??¡ê²Œ.(ê°€?ì¥ì¹˜ë‚˜ ?´ë? ssdê°™ì?ê±??œì™¸, ëºë‹¤?¼ì? ëª»í•˜?ˆê¹Œ)
    const char *sub = udev_device_get_subsystem(d);
    if (!sub) return 0; //?œë¸Œ ?œìŠ¤?œì´ ì¡´ì¬?˜ê³ 

    if (!strcmp(sub,"usb"))  //usbì¤‘ì—??
    {
        const char *dt = udev_device_get_devtype(d);
        if (!dt || strcmp(dt,"usb_device")) return 0;   // usb_device ?„ë‹ˆë©??œì™¸

        const char *ven = udev_device_get_sysattr_value(d,"idVendor");
        if (ven && !strcmp(ven,"1d6b")) return 0;       // ê°€??ë£¨íŠ¸?ˆë¸Œ(Linux Foundation) ?œì™¸

        return 1;                                        // ?µê³¼
    }

    if (!strcmp(sub,"block")) //?€???¥ì¹˜ ì¤‘ì—??
    {
        const char *dt = udev_device_get_devtype(d);
        if (!dt || strcmp(dt,"disk")) return 0;        // diskë§? partition ?œì™¸

        const char *bus = udev_device_get_property_value(d,"ID_BUS");
        return bus && !strcmp(bus,"usb");             // USB ?€?¥ì†Œë§?
    }

    if (!strcmp(sub,"drm"))
    {
        const char *st = udev_device_get_sysattr_value(d,"status");
        return st && !strcmp(st,"connected");   // ?°ê²°??ê²ƒë§Œ ì²˜ë¦¬
    }

    if (!strcmp(sub,"input")) {   //input?ì„œ : mouse/keyboardë§?
        return udev_device_get_property_value(d,"ID_INPUT_MOUSE")||udev_device_get_property_value(d,"ID_INPUT_KEYBOARD");
    }

    return 1;  // sound ?µê³¼
}

void init_scanning(struct udev* u) //?œì‘ ???¤ìº” 1 ???˜í–‰
{
    struct udev_enumerate* e = udev_enumerate_new(u); //enumerate = ?„ì¬ ?íƒœ ?¤ëƒ…??

    udev_enumerate_add_match_subsystem(e, "usb");    // filter?€ ?™ì¼ 5ê°?
    udev_enumerate_add_match_subsystem(e, "block");
    udev_enumerate_add_match_subsystem(e, "drm");
    udev_enumerate_add_match_subsystem(e, "input");
    udev_enumerate_add_match_subsystem(e, "sound");
    udev_enumerate_scan_devices(e);                  // ?¤ìº” ?¤í–‰

    struct udev_list_entry* list = udev_enumerate_get_list_entry(e), *entry;

    udev_list_entry_foreach(entry, list)
    {
        const char* path = udev_list_entry_get_name(entry);
        struct udev_device* d = udev_device_new_from_syspath(u, path);

        if(!d) continue;
        if (!keep_device(d)) { udev_device_unref(d); continue; }


        /*?ì„± ì¶”ì¶œ*/
        const char* sub = udev_device_get_subsystem(d);

        char model[64], serial[64], name[64];
        extract_id(d, model, serial, name);

        dev_table_add(path, sub, model, serial,name);

        printf("[init] sub=\"%s\" name=\"%s\" model=\"%s\" serial=\"%s\" | count=%d\n", sub, name, model, serial, dev_table_count);

        udev_device_unref(d); //? ë‹¹ ?´ì œ

    }
    udev_enumerate_unref(e); //? ë‹¹?´ì œ
}


int main()
{
    /*socket settings*/
    if (set_socket() == -1) { printf("[Device] socket setting failure.\n"); return 1; }



    struct udev *u = udev_new(); // udev ì»¨í…?¤íŠ¸ ?ì„± (ëª¨ë“  API ?œì‘??
    struct udev_monitor *m = udev_monitor_new_from_netlink(u, "udev");  // netlink ê¸°ë°˜ ëª¨ë‹ˆ???ì„± (ì»¤ë„ ?´ë²¤???˜ì‹ ??, udevd(?°ëª¬)??ì£¼ëŠ” ëª¨ë“  ê°??˜ì‹ 
    //netlink = ì»¤ë„ê³?? ì?ê³µê°„ ?µì‹  ?Œì¼“.

    /*ëª¨ë‹ˆ??filter ?¤ì •, ?„ìš”?†ëŠ” ?´ë²¤?¸ëŠ” ?ˆë°›??/
    udev_monitor_filter_add_match_subsystem_devtype(m,"usb","usb_device");  //usbë¡??°ê²°?˜ëŠ” ?¥ì¹˜ ?„ë°˜, ê·?ì¤?usb_deviceë§?ë°›ìŒ(?¥ì¹˜??1ê°?
    udev_monitor_filter_add_match_subsystem_devtype(m,"block","disk");        //?€???¥ì¹˜, NULL ?°ë©´ ?€???¥ì¹˜ ?œë¸Œ ?œìŠ¤???„ì²´ë¥?ë°›ìŒ, ?Œí‹°?˜ì? ?ˆë°›ê²?
    udev_monitor_filter_add_match_subsystem_devtype(m,"drm",NULL);          //display
    udev_monitor_filter_add_match_subsystem_devtype(m,"input",NULL);        // ?¤ë³´??ë§ˆìš°?????…ë ¥?¥ì¹˜
    udev_monitor_filter_add_match_subsystem_devtype(m,"sound",NULL);        //?¤ë””???¥ì¹˜


    udev_monitor_enable_receiving(m); // ?˜ì‹  ?œì„±??(???¸ì¶œ ?„ë????´ë²¤???ì‰ ?œì‘)

    init_scanning(u);//?œì‘ ???¤ìº” 1???˜í–‰
    send_table(); //?¤ìº” ?•ë³´ ?„ë‹¬

    int fd = udev_monitor_get_fd(m);  // ëª¨ë‹ˆ??fd ?ë“, ?´ë²¤?????´ë? ë³´ê¸°, ?´ë²¤???”ë‚˜ ?•ì¸?? ?¸ë°?†ì´ while?„ëŠ”ê±?ë°©ì?.

    while (1)
    {
        /*?´ë²¤???˜ì‹ */
        struct udev_device *d = udev_monitor_receive_device(m);  // ?´ë²¤??1ê±??˜ì‹ . ?¼ë¸”ë¡œí‚¹ ???†ìœ¼ë©?NULL ì¦‰ì‹œ ë°˜í™˜ ??busy-wait(CPU 100%)
        if (!d) continue; // ?´ë²¤???†ìŒ ???¬ì‹œ??

        if (!keep_device(d)) { udev_device_unref(d); continue; }

        /*?´ë²¤???„í„°ë§? add/removeë§?ë°›ë„ë¡?ì²˜ë¦¬*/
        const char* act = udev_device_get_action(d);
        if (!act) {udev_device_unref(d); continue;} //act ê°€ NULL ??ê°€?¥ì„±
        if (strcmp(act,"add") && strcmp(act,"remove")) { udev_device_unref(d); continue; }


        /*?ì„± ?»ê¸°*/
        const char *sub = udev_device_get_subsystem(d);
        const char *path = udev_device_get_syspath(d);       // remove ë§¤ì¹­??

        char model[64],serial[64],name[64];
        extract_id(d,model,serial,name);

        if (!strcmp(act, "add"))
            dev_table_add(path, sub, model, serial,name);
        else
        {
            if (!strcmp(sub,"input")) dev_table_remove_by_role(sub, model,name);  // roleë¡?ë§¤ì¹­
            else                      dev_table_remove(path);                     // syspathë¡?ë§¤ì¹­
        }

        send_table(); //send data to aggregator.

        printf("[%s] sub=\"%s\" name=\"%s\" model=\"%s\" serial=\"%s\" | count=%d\n", act, sub, name, model, serial, dev_table_count);


        udev_device_unref(d);   // ?¥ì¹˜ ê°ì²´ ?´ì œ (?„ìˆ˜, ?´ë²¤?¸ë§ˆ?????˜ë©´ ?„ìˆ˜)
    }



}
