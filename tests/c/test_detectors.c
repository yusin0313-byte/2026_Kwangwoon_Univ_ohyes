/*
 * SPEC-ONLY -- does not compile yet.
 *
 * Covers the pure, hardware-independent logic inside the context detectors
 * (detector/*.c). Most detector code talks directly to real hardware/tools
 * (iw, wpa_cli, D-Bus/BlueZ, libudev, /proc) and isn't realistically unit
 * testable without a much bigger mocking effort -- these are the specific
 * functions that don't touch any of that and can be tested in isolation:
 *
 *   - is_number()      detector/process_detector.c:47
 *   - compare_rssi()   detector/bt_detector_dbus.c:153
 *   - extract_mac()    detector/bt_detector_dbus.c:214
 *   - find_dup()       detector/dev_detector.c:65  (needs dev_table state, see below)
 *
 * wifi_detector.c and gateway_detector.c don't currently have an equivalent
 * pure-logic function separated out from their `iw`/`wpa_cli`/socket calls
 * -- nothing to test here yet without refactoring those first.
 *
 * All four target functions are `static` (file-scoped) today. Two ways to
 * make this file actually compile, either works:
 *
 *   (a) Drop `static` from just these four functions and declare them in a
 *       small shared header the detector .c files already include.
 *   (b) Directly #include the detector .c files here, renaming their main()
 *       first so it doesn't collide with this file's main():
 *         #define main bt_detector_main
 *         #include "../../detector/bt_detector_dbus.c"
 *         #undef main
 *       This also gives direct access to file-scoped state like
 *       dev_table/dev_table_count in dev_detector.c, which find_dup()'s
 *       tests need to seed via dev_table_add() and reset between cases.
 *       Whichever detector .c file is included this way still needs its
 *       real dependencies available at compile time (glib/gio for bt,
 *       libudev for dev) -- fine on the actual dev/CI Linux box, just not
 *       on this Windows machine.
 */

#include <assert.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>

#include "caafs_struct.h" /* BTDevice */

/* Forward declarations matching the real (currently static) signatures --
 * remove once option (a) or (b) above is wired up for real. */
int is_number(const char *str);
int compare_rssi(const void *a, const void *b);
void extract_mac(const gchar *object_path, gchar *mac, gsize mac_size);
int find_dup(const char *sub, const char *model, const char *serial, const char *name);
void dev_table_add(const char *syspath, const char *sub, const char *model,
                    const char *serial, const char *name);
extern int dev_table_count; /* reset to 0 between find_dup tests */

/* --- is_number (process_detector.c) -- filters /proc entries down to
 * numeric pid directories -------------------------------------------------- */
static void test_is_number(void) {
    assert(is_number("123") == 1);
    assert(is_number("0") == 1);
    assert(is_number("") == 0);
    assert(is_number(NULL) == 0);
    assert(is_number("12a") == 0);
    assert(is_number("-5") == 0); /* '-' isn't a digit -- /proc pids never have one anyway */
    assert(is_number(" 12") == 0); /* leading space must not slip through */
    printf("PASS: %s\n", __func__);
}

/* --- compare_rssi (bt_detector_dbus.c) -- qsort comparator that orders the
 * BT device table strongest-signal-first ----------------------------------- */
static void test_compare_rssi_orders_strongest_first(void) {
    BTDevice stronger = {0};
    stronger.rssi = -40;
    BTDevice weaker = {0};
    weaker.rssi = -80;

    assert(compare_rssi(&stronger, &weaker) < 0); /* stronger sorts before weaker */
    assert(compare_rssi(&weaker, &stronger) > 0);
    assert(compare_rssi(&stronger, &stronger) == 0);
    printf("PASS: %s\n", __func__);
}

/* --- extract_mac (bt_detector_dbus.c) -- parses a BlueZ D-Bus object path
 * into a colon-separated MAC address ---------------------------------------- */
static void test_extract_mac_parses_bluez_object_path(void) {
    char mac[32] = {0};

    extract_mac("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF", mac, sizeof(mac));
    assert(strcmp(mac, "AA:BB:CC:DD:EE:FF") == 0);

    extract_mac("/org/bluez/hci0", mac, sizeof(mac)); /* no dev_ segment */
    assert(strcmp(mac, "unknown") == 0);

    printf("PASS: %s\n", __func__);
}

/* --- find_dup (dev_detector.c) -- subsystem-specific dedup rules:
 *   "input" devices dedupe by model+name (serial is often empty/unstable)
 *   "drm"   devices are never deduped
 *   anything else dedupes by model+serial ------------------------------------ */
static void test_find_dup_default_matches_model_and_serial(void) {
    dev_table_count = 0;
    dev_table_add("/sys/dev1", "usb", "SanDisk", "SN123", "USB Drive");

    assert(find_dup("usb", "SanDisk", "SN123", "USB Drive") == 0);
    assert(find_dup("usb", "SanDisk", "SN999", "USB Drive") == -1); /* different serial */
    printf("PASS: %s\n", __func__);
}

static void test_find_dup_input_subsystem_ignores_serial(void) {
    dev_table_count = 0;
    dev_table_add("/sys/dev2", "input", "Generic Keyboard", "", "Keyboard");

    assert(find_dup("input", "Generic Keyboard", "any-serial-at-all", "Keyboard") == 0);
    printf("PASS: %s\n", __func__);
}

static void test_find_dup_drm_never_dedupes(void) {
    dev_table_count = 0;
    dev_table_add("/sys/dev3", "drm", "GPU", "SN1", "Display");

    assert(find_dup("drm", "GPU", "SN1", "Display") == -1);
    printf("PASS: %s\n", __func__);
}

int main(void) {
    test_is_number();
    test_compare_rssi_orders_strongest_first();
    test_extract_mac_parses_bluez_object_path();
    test_find_dup_default_matches_model_and_serial();
    test_find_dup_input_subsystem_ignores_serial();
    test_find_dup_drm_never_dedupes();

    printf("\nAll detector spec tests passed.\n");
    return 0;
}
