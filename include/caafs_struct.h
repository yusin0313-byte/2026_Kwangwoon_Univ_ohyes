#ifndef CAAFS_STRUCT
#define CAAFS_STRUCT

/*블루투스 용 */
#include <glib.h> /*확장 버전 libc*/
#include <gio/gio.h> /*io 관련*/

typedef struct
{
    gchar mac[18];
    gint16 rssi;
    time_t last_seen;

} BTDevice;



#endif /*CAAFS_STRUCT*/
