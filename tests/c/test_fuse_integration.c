/*
 * QA-LEVEL: L1
 * QA-WHAT:  실제 xattr 로 폴더 상속·우선순위·변경 콜백 차단
 * QA-NEEDS: 리눅스(xattr). 마운트는 불필요
 * QA-RUN:   make test-c
 * QA-COVERS: E1 E2 E3 E8~E11 E12 E13 E14 E15 E21 E22 E23 E28 E29
 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <semaphore.h>
#include <time.h>

/* E23 용 — 문맥 스냅샷이 몇 번 떴는지 센다.
 * `sem_timedwait` 을 쓰는 곳은 `shm_snapshot()` 하나뿐이므로(`fuse_passthrough.c:337`)
 * 호출 횟수가 곧 스냅샷 횟수다. 테스트에서만 갈아끼운다. */
static int snapshot_count = 0;

static int test_sem_timedwait(sem_t *sema, const struct timespec *deadline)
{
    snapshot_count++;
    return sem_timedwait(sema, deadline);
}

#define sem_timedwait test_sem_timedwait

/* Include the daemon implementation so its internal policy resolver and FUSE
 * callbacks can be exercised without mounting a filesystem. */
#define main caafs_daemon_embedded_main
#include "../../src/fuse_passthrough.c"
#undef main

typedef struct {
    char names[32][NAME_MAX + 1];
    size_t count;
} DirectoryEntries;

static char test_root[PATH_MAX];

static void physical_path(char out[PATH_MAX], const char *path)
{
    int written = snprintf(out, PATH_MAX, "%s%s", test_root, path);
    assert(written > 0 && written < PATH_MAX);
}

static void make_directory(const char *path)
{
    char fullpath[PATH_MAX];
    physical_path(fullpath, path);
    assert(mkdir(fullpath, 0755) == 0);
}

static void make_file(const char *path)
{
    char fullpath[PATH_MAX];
    physical_path(fullpath, path);
    int fd = open(fullpath, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    assert(fd >= 0);
    assert(write(fd, "data", 4) == 4);
    assert(close(fd) == 0);
}

static void set_policy(const char *path, const char *policy)
{
    char fullpath[PATH_MAX];
    physical_path(fullpath, path);
    assert(lsetxattr(fullpath, "user.cafs.policy", policy, strlen(policy), 0) == 0);
}

static int collect_entry(void *buffer, const char *name, const struct stat *st,
                         off_t offset, enum fuse_fill_dir_flags flags)
{
    (void)st;
    (void)offset;
    (void)flags;
    DirectoryEntries *entries = buffer;
    assert(entries->count < 32);
    snprintf(entries->names[entries->count], sizeof(entries->names[0]), "%s", name);
    entries->count++;
    return 0;
}

static bool contains_entry(const DirectoryEntries *entries, const char *name)
{
    for (size_t i = 0; i < entries->count; i++) {
        if (strcmp(entries->names[i], name) == 0) return true;
    }
    return false;
}

static void test_parent_deny_is_inherited(void)
{
    make_directory("/deny_parent");
    make_file("/deny_parent/file.txt");
    set_policy("/deny_parent", "parent|X|X|deny");

    char action[64] = {0};
    bool matched_at_self = true;
    assert(resolve_policy("/deny_parent/file.txt", action, &matched_at_self) == POLICY_DENY);
    assert(!matched_at_self);
    assert(strcmp(action, "DENY_ACCESS") == 0);

    struct fuse_file_info fi = {0};
    fi.flags = O_RDONLY;
    assert(caf_open("/deny_parent/file.txt", &fi) == -EACCES);
}

static void test_nearest_non_allowing_policy_wins(void)
{
    make_directory("/nearest");
    make_file("/nearest/file.txt");
    set_policy("/nearest", "parent|X|X|deny");
    set_policy("/nearest/file.txt", "child|X|X|read_only");

    char action[64] = {0};
    bool matched_at_self = false;
    assert(resolve_policy("/nearest/file.txt", action, &matched_at_self) == POLICY_READ_ONLY);
    assert(matched_at_self);
    assert(strcmp(action, "READ_ONLY_MODE") == 0);
}

static void test_show_overrides_inherited_deny(void)
{
    make_directory("/show_child");
    make_file("/show_child/file.txt");
    set_policy("/show_child", "parent|X|X|deny");
    set_policy("/show_child/file.txt", "child|X|X|show");

    char action[64] = {0};
    bool matched_at_self = false;
    assert(resolve_policy("/show_child/file.txt", action, &matched_at_self) == POLICY_SHOW);
    assert(matched_at_self);
    assert(strcmp(action, "SHOW_ALLOW") == 0);

    struct fuse_file_info fi = {0};
    fi.flags = O_RDONLY;
    assert(caf_open("/show_child/file.txt", &fi) == 0);
    assert(caf_release("/show_child/file.txt", &fi) == 0);
}

static void test_same_node_show_overrides_restrictive_policies(void)
{
    make_file("/multi.txt");
    set_policy("/multi.txt", "show|X|X|show\nreadonly|X|X|read_only\ndeny|X|X|deny");
    char action[64] = {0};
    assert(evaluate_policy_node("/multi.txt", action) == POLICY_SHOW);
    assert(strcmp(action, "SHOW_ALLOW") == 0);
}

static void test_deny_hide_directory_listing_rules(void)
{
    make_directory("/hidden_folder");
    make_file("/hidden_folder/secret.txt");
    set_policy("/hidden_folder", "hidden|X|X|X|X|X|X|X|deny|true");

    DirectoryEntries root_entries = {0};
    assert(caf_readdir("/", &root_entries, collect_entry, 0, NULL, 0) == 0);
    assert(contains_entry(&root_entries, "hidden_folder"));

    DirectoryEntries child_entries = {0};
    assert(caf_readdir("/hidden_folder", &child_entries, collect_entry, 0, NULL, 0) == 0);
    assert(!contains_entry(&child_entries, "secret.txt"));
}

static void test_read_only_parent_blocks_modifying_callbacks(void)
{
    make_directory("/readonly_parent");
    make_file("/readonly_parent/file.txt");
    set_policy("/readonly_parent", "readonly|X|X|read_only");

    struct fuse_file_info fi = {0};
    fi.flags = O_WRONLY;
    assert(caf_open("/readonly_parent/file.txt", &fi) == -EACCES);
    assert(caf_create("/readonly_parent/new.txt", 0644, &fi) == -EACCES);
    assert(caf_mkdir("/readonly_parent/new_dir", 0755) == -EACCES);
    assert(caf_unlink("/readonly_parent/file.txt") == -EACCES);
    assert(caf_rename("/readonly_parent/file.txt", "/renamed.txt", 0) == -EACCES);
    assert(caf_chmod("/readonly_parent/file.txt", 0600, NULL) == -EACCES);
    assert(caf_write("/readonly_parent/file.txt", "x", 1, 0, &fi) == -EACCES);

    fi.flags = O_RDONLY;
    assert(caf_open("/readonly_parent/file.txt", &fi) == 0);
    assert(caf_release("/readonly_parent/file.txt", &fi) == 0);
}

/*
 * E13 — `read` 의 정책 검사.
 *
 * 핵심은 "이미 열어 둔 파일도 문맥이 바뀌면 막힌다" 이다. `open` 할 때만 보면
 * 회사에서 열어 둔 파일이 집에 가서도 계속 읽힌다.
 *
 * 문맥 변화는 감지기 없이 `ctx_generation` 을 직접 올려 흉내 낸다 —
 * 데몬도 `ctx_watch()` 가 변화를 보면 같은 값을 올려
 * `read_policy_status()` 의 (세대, 경로) 캐시를 무효화한다.
 */
static void test_read_is_blocked_when_context_changes(void)
{
    make_directory("/read_check");
    make_file("/read_check/file.txt");

    /* 1) 정책이 없으면 열고 읽는 데 지장이 없다 — 정책 검사가 전부를 막으면 안 된다 */
    struct fuse_file_info fi = {0};
    fi.flags = O_RDONLY;
    assert(caf_open("/read_check/file.txt", &fi) == 0);

    char buf[8] = {0};
    assert(caf_read("/read_check/file.txt", buf, 4, 0, &fi) == 4);
    assert(memcmp(buf, "data", 4) == 0);

    /* 2) 열어 둔 채로 deny 가 되면 그 다음 read 부터 막힌다 */
    set_policy("/read_check/file.txt", "readcheck|X|X|deny");
    ctx_generation++;

    assert(caf_read("/read_check/file.txt", buf, 4, 0, &fi) == -EACCES);

    /* 파일 자체는 아직 열려 있으므로 닫는 것은 정상이다 */
    assert(caf_release("/read_check/file.txt", &fi) == 0);
}

/*
 * E28·E29 — read 판정 캐시의 TTL(1초).
 *
 * 세대를 올리지 않은 채 정책만 바꾼다. 이것이 두 상황을 같이 흉내 낸다 —
 * 웹 UI 가 백킹 파일에 정책을 써서 데몬이 모르는 경우(E28)와
 * ctx_watch 가 멈춰 세대가 안 오르는 경우(E29). 둘 다 캐시가 1초를
 * 넘기면 다시 판정해 막혀야 한다.
 */
static void test_read_cache_expires_without_generation_change(void)
{
    make_directory("/read_ttl");
    make_file("/read_ttl/file.txt");

    struct fuse_file_info fi = {0};
    fi.flags = O_RDONLY;
    assert(caf_open("/read_ttl/file.txt", &fi) == 0);

    char buf[8] = {0};
    assert(caf_read("/read_ttl/file.txt", buf, 4, 0, &fi) == 4);  /* 여기서 캐시가 찬다 */

    /* 정책만 바꾸고 ctx_generation 은 건드리지 않는다 */
    set_policy("/read_ttl/file.txt", "readttl|X|X|deny");

    /* 같은 초 안이면 캐시가 살아 있을 수 있으므로 다음 초까지 기다린다.
       sleep(1) 대신 초가 바뀌는 순간까지만 기다려 테스트 시간을 줄인다. */
    time_t start = time(NULL);
    for (int i = 0; i < 150 && time(NULL) == start; i++) {
        usleep(10000);   /* 10ms × 최대 150 = 1.5초 */
    }
    assert(time(NULL) != start);

    assert(caf_read("/read_ttl/file.txt", buf, 4, 0, &fi) == -EACCES);

    assert(caf_release("/read_ttl/file.txt", &fi) == 0);
}

/* 공유 메모리 대신 지역 버퍼를 문맥으로 붙인다 — aggregator 없이 돌리기 위한 것 */
static Context fake_context;
static sem_t fake_sema;

static void attach_fake_context(void)
{
    memset(&fake_context, 0x5A, sizeof(fake_context));   /* 0 이 아닌 값이라야 복사 여부가 보인다 */
    assert(sem_init(&fake_sema, 0, 1) == 0);
    shm_context = &fake_context;
    shm_sema = &fake_sema;
}

/*
 * E15 — hide 는 `getattr`/`opendir` 에서도 막는다.
 * 목록에서만 빼면 이름을 아는 사람은 크기·존재를 알 수 있다.
 * 단 폴더 자신에게 걸린 정책은 그 폴더를 숨기지 않고 안쪽에만 상속된다.
 */
static void test_hide_blocks_getattr_and_opendir(void)
{
    make_directory("/hidden_probe");
    make_file("/hidden_probe/secret.txt");
    set_policy("/hidden_probe", "hideprobe|X|X|X|X|X|X|X|deny|true");

    struct stat st;
    assert(caf_getattr("/hidden_probe/secret.txt", &st, NULL) == -ENOENT);  /* 안쪽은 없는 셈 */
    assert(caf_getattr("/hidden_probe", &st, NULL) == 0);                   /* 폴더 자신은 보인다 */

    struct fuse_file_info fi = {0};
    assert(caf_opendir("/hidden_probe", &fi) == 0);
}

/*
 * E21 — 같은 노드에 `deny` 와 `deny+hide` 가 같이 있으면
 * **적힌 순서와 무관하게** `deny+hide` 가 이긴다(DENY_HIDE 4 > DENY 3).
 */
static void test_deny_hide_wins_regardless_of_order(void)
{
    make_file("/rank_order.txt");
    set_policy("/rank_order.txt", "r1|X|X|deny\nr2|X|X|X|X|X|X|X|deny|true");

    make_file("/rank_reverse.txt");
    set_policy("/rank_reverse.txt", "r1|X|X|X|X|X|X|X|deny|true\nr2|X|X|deny");

    char action[64] = {0};
    assert(evaluate_policy_node("/rank_order.txt", action) == POLICY_DENY_HIDE);
    assert(evaluate_policy_node("/rank_reverse.txt", action) == POLICY_DENY_HIDE);
}

/*
 * E22 — 문맥은 세마포어 안에서 통째로 복사하고 끝나면 되돌려 놓는다.
 * `sem_post` 가 빠지면 두 번째 판정부터 데몬 전체가 멈춘다.
 */
static void test_context_snapshot_is_atomic(void)
{
    attach_fake_context();

    Context copy;
    memset(&copy, 0, sizeof(copy));
    assert(shm_snapshot(&copy) == 0);
    assert(memcmp(&copy, &fake_context, sizeof(Context)) == 0);   /* 그대로 복사됐나 */

    int value = -1;
    assert(sem_getvalue(&fake_sema, &value) == 0);
    assert(value == 1);                                           /* 잡았다가 놓았나 */
}

/*
 * E23 — 문맥 스냅샷은 **노드당 한 번**이다.
 * 줄마다 다시 뜨면 줄별로 다른 문맥으로 판정돼 결과가 섞인다.
 */
static void test_context_snapshot_is_taken_once_per_node(void)
{
    attach_fake_context();

    make_file("/three_lines.txt");
    set_policy("/three_lines.txt", "l1|X|X|read_only\nl2|X|X|deny\nl3|X|X|show");

    char action[64] = {0};
    snapshot_count = 0;
    assert(evaluate_policy_node("/three_lines.txt", action) == POLICY_SHOW);
    assert(snapshot_count == 1);                                  /* 줄이 셋이어도 한 번 */
}

static void cleanup(void)
{
    const char *files[] = {
        "/deny_parent/file.txt",
        "/nearest/file.txt",
        "/show_child/file.txt",
        "/multi.txt",
        "/hidden_folder/secret.txt",
        "/readonly_parent/file.txt",
        "/read_check/file.txt",
        "/read_ttl/file.txt",
        "/hidden_probe/secret.txt",
        "/rank_order.txt",
        "/rank_reverse.txt",
        "/three_lines.txt",
        "/xattr_hidden.txt",
    };
    const char *directories[] = {
        "/deny_parent",
        "/nearest",
        "/show_child",
        "/hidden_folder",
        "/readonly_parent",
        "/read_check",
        "/read_ttl",
        "/hidden_probe",
    };

    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char fullpath[PATH_MAX];
        physical_path(fullpath, files[i]);
        assert(unlink(fullpath) == 0);
    }
    for (size_t i = 0; i < sizeof(directories) / sizeof(directories[0]); i++) {
        char fullpath[PATH_MAX];
        physical_path(fullpath, directories[i]);
        assert(rmdir(fullpath) == 0);
    }
    assert(rmdir(test_root) == 0);
}

/* 정책 속성은 마운트에서 읽을 수도, 목록에서 볼 수도 없다. 다른 속성은 그대로 보인다 */
static void test_policy_xattr_is_hidden_from_mount(void)
{
    make_file("/xattr_hidden.txt");
    set_policy("/xattr_hidden.txt", "r|X|X|aa:bb:cc:dd:ee:ff|X|X|X|X|deny");

    char fullpath[PATH_MAX];
    physical_path(fullpath, "/xattr_hidden.txt");
    assert(lsetxattr(fullpath, "user.other", "v", 1, 0) == 0);

    /* 읽기: 크기 조회든 값 읽기든 "없음" */
    char value[256];
    assert(caf_getxattr("/xattr_hidden.txt", POLICY_XATTR_NAME, NULL, 0) == -ENODATA);
    assert(caf_getxattr("/xattr_hidden.txt", POLICY_XATTR_NAME, value, sizeof(value)) == -ENODATA);
    assert(caf_getxattr("/xattr_hidden.txt", "user.other", value, sizeof(value)) == 1);

    /* 목록: 크기 조회와 실제 목록 길이가 같고, 정책 이름이 없고, 다른 이름은 있다 */
    int needed = caf_listxattr("/xattr_hidden.txt", NULL, 0);
    assert(needed > 0);
    char names[1024];
    int got = caf_listxattr("/xattr_hidden.txt", names, sizeof(names));
    assert(got == needed);
    bool saw_other = false;
    for (int offset = 0; offset < got; offset += (int)strlen(names + offset) + 1) {
        assert(strcmp(names + offset, POLICY_XATTR_NAME) != 0);
        if (strcmp(names + offset, "user.other") == 0) saw_other = true;
    }
    assert(saw_other);

    /* 버퍼가 모자라면 ERANGE */
    assert(caf_listxattr("/xattr_hidden.txt", names, 3) == -ERANGE);

    /* 숨긴 것이지 지운 것이 아니다 — 판정이 읽는 백킹에는 정책이 그대로 있다 */
    assert(lgetxattr(fullpath, POLICY_XATTR_NAME, value, sizeof(value)) > 0);
}

/* 데몬의 방 판정 — 최근 3회 중앙값 + 지문별 직전 상태(3상태).
   지문 AP1 -50, AP2 -60, AP3 -70, 보통(10/14).
     안   (-50,-60,-70) 거리 0
     애매 (-68,-78,-70) 거리 (18+18+0)/3 = 12   → 직전 유지
     밖   (-75,-80,-80) 거리 (25+20+10)/3 ≈ 18.3 */
static void set_room_scan(Context *context, time_t stamp, int s1, int s2, int s3)
{
    memset(context->Wifis, 0, sizeof(context->Wifis));
    const char *bssids[] = { "00:11:22:33:44:01", "00:11:22:33:44:02", "00:11:22:33:44:03" };
    const int signals[] = { s1, s2, s3 };
    for (int i = 0; i < 3; i++) {
        snprintf(context->Wifis[i].bssid, sizeof(context->Wifis[i].bssid), "%s", bssids[i]);
        context->Wifis[i].signal = signals[i];
    }
    context->wifi_updated_at = stamp;       /* 새 스캔 표시 — 데몬이 이력에 하나 넣는다 */
}

static void test_room_judge_keeps_state_in_between(void)
{
    const char *token = "room:통합~보통~001122334401=-50;001122334402=-60;001122334403=-70";
    Context context;
    memset(&context, 0, sizeof(context));

    /* 처음 보는 지문은 "밖" 에서 시작 — 첫 스캔이 거리 0 이라 바로 안 */
    set_room_scan(&context, 1001, -50, -60, -70);
    assert(daemon_room_judge(token, &context) == 1);
    /* 같은 스캔으로 여러 번 불러도 같다(이력에 중복으로 안 쌓인다) */
    assert(daemon_room_judge(token, &context) == 1);

    /* 애매 3회 — 중앙값이 12 가 되어도 사이 구간이라 "안" 유지 */
    for (time_t t = 1002; t <= 1004; t++) {
        set_room_scan(&context, t, -68, -78, -70);
        assert(daemon_room_judge(token, &context) == 1);
    }

    /* 밖 1회 — 중앙값(밖, 애매, 애매)은 애매라 아직 안. 2회째에 중앙값이 밖 → 밖 */
    set_room_scan(&context, 1005, -75, -80, -80);
    assert(daemon_room_judge(token, &context) == 1);
    set_room_scan(&context, 1006, -75, -80, -80);
    assert(daemon_room_judge(token, &context) == 0);

    /* 다시 애매 3회 — 이번엔 직전이 "밖" 이라 밖 유지 */
    for (time_t t = 1007; t <= 1009; t++) {
        set_room_scan(&context, t, -68, -78, -70);
        assert(daemon_room_judge(token, &context) == 0);
    }

    /* 안 2회 — 중앙값이 안쪽(거리 0)으로 → 안 */
    set_room_scan(&context, 1010, -50, -60, -70);
    daemon_room_judge(token, &context);
    set_room_scan(&context, 1011, -50, -60, -70);
    assert(daemon_room_judge(token, &context) == 1);

    /* 잘못된 토큰은 밖 */
    assert(daemon_room_judge("room:통합~크게~001122334401=-50", &context) == 0);
}

int main(void)
{
    char root_template[] = "/tmp/caafs_fuse_test_XXXXXX";
    char *created = mkdtemp(root_template);
    assert(created != NULL);
    snprintf(test_root, sizeof(test_root), "%s", created);
    rootdir = test_root;
    external_fd = -1;

    test_parent_deny_is_inherited();
    test_nearest_non_allowing_policy_wins();
    test_show_overrides_inherited_deny();
    test_same_node_show_overrides_restrictive_policies();
    test_deny_hide_directory_listing_rules();
    test_read_only_parent_blocks_modifying_callbacks();
    test_read_is_blocked_when_context_changes();
    test_read_cache_expires_without_generation_change();
    test_hide_blocks_getattr_and_opendir();
    test_deny_hide_wins_regardless_of_order();
    test_context_snapshot_is_atomic();
    test_context_snapshot_is_taken_once_per_node();
    test_policy_xattr_is_hidden_from_mount();
    test_room_judge_keeps_state_in_between();

    cleanup();
    puts("PASS: FUSE inheritance and callback tests");
    return 0;
}
