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
#define CAAFS_TESTING 1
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
    /* Direct backing changes require the documented explicit invalidation. */
    policy_cache_invalidate("test_set_policy");
}

static void publish_generation_token(const char *token)
{
    char temporary_path[PATH_MAX];
    int written = snprintf(temporary_path, sizeof(temporary_path),
                           "%s.tmp", policy_generation_file);
    assert(written > 0 && written < (int)sizeof(temporary_path));
    int fd = open(temporary_path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    assert(fd >= 0);
    assert(write(fd, token, strlen(token)) == (ssize_t)strlen(token));
    assert(close(fd) == 0);
    assert(rename(temporary_path, policy_generation_file) == 0);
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

static size_t count_actual_entries(const DirectoryEntries *entries)
{
    size_t count = 0;

    for (size_t i = 0; i < entries->count; i++) {
        if (strcmp(entries->names[i], ".") != 0 &&
            strcmp(entries->names[i], "..") != 0) {
            count++;
        }
    }

    return count;
}

static Context *mid_readdir_context;
static int mid_readdir_hook_calls;

/* caf_readdir가 첫 실제 항목을 filler에 넘긴 뒤 호출한다. 이 시점부터 남은
   항목은 새 문맥과 새 ctx_generation으로 판정돼야 한다. */
static void switch_context_after_first_readdir_entry(void)
{
    assert(mid_readdir_context != NULL);
    assert(mid_readdir_hook_calls == 0);

    snprintf(mid_readdir_context->Wifis[0].bssid,
             sizeof(mid_readdir_context->Wifis[0].bssid),
             "%s", "AA:BB:CC:DD:EE:FF");
    mid_readdir_context->Wifis[0].signal = -40;
    ctx_generation++;
    mid_readdir_hook_calls++;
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

/* readdir 지역 캐시는 호출을 넘지 않는다. 백업 경로에서 정책 xattr을 고친 직후
   다음 목록 조회가 새 부모 정책을 써야 한다. */
static void test_readdir_rechecks_parent_xattr_between_calls(void)
{
    make_directory("/readdir_xattr");
    make_file("/readdir_xattr/plain.txt");
    set_policy("/readdir_xattr", "hidden|X|X|X|X|X|X|X|deny|true");

    DirectoryEntries hidden_entries = {0};
    assert(caf_readdir("/readdir_xattr", &hidden_entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(!contains_entry(&hidden_entries, "plain.txt"));

    set_policy("/readdir_xattr", "shown|X|X|show");

    DirectoryEntries visible_entries = {0};
    assert(caf_readdir("/readdir_xattr", &visible_entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(contains_entry(&visible_entries, "plain.txt"));
}

/* 자식 자신의 결과는 부모 캐시보다 항상 우선이다. show·auto_run은 상속을 끊어
   목록에 남고, 자식 자신의 deny+hide는 계속 숨겨져야 한다. */
static void test_readdir_preserves_child_policy_priority(void)
{
    make_directory("/readdir_priority");
    make_file("/readdir_priority/plain.txt");
    make_file("/readdir_priority/shown.txt");
    make_file("/readdir_priority/autorun.txt");
    make_file("/readdir_priority/direct_hidden.txt");
    set_policy("/readdir_priority", "parent|X|X|X|X|X|X|X|deny|true");
    set_policy("/readdir_priority/shown.txt", "show|X|X|show");
    set_policy("/readdir_priority/autorun.txt", "run|X|X|auto_run");
    set_policy("/readdir_priority/direct_hidden.txt",
               "hide|X|X|X|X|X|X|X|deny|true");

    DirectoryEntries entries = {0};
    assert(caf_readdir("/readdir_priority", &entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(!contains_entry(&entries, "plain.txt"));
    assert(contains_entry(&entries, "shown.txt"));
    assert(contains_entry(&entries, "autorun.txt"));
    assert(!contains_entry(&entries, "direct_hidden.txt"));
}

/* 파일 이동으로 조상 정책이 달라진 뒤에도 지역 캐시가 이전 부모 결과를 누수하면
   안 된다. 정책 없는 파일은 deny+hide 부모 밖으로 옮긴 다음 목록에 보여야 한다. */
static void test_readdir_rechecks_parent_after_rename(void)
{
    make_directory("/move_source");
    make_directory("/move_destination");
    make_file("/move_source/moved.txt");
    set_policy("/move_source", "parent|X|X|X|X|X|X|X|deny|true");

    DirectoryEntries source_entries = {0};
    assert(caf_readdir("/move_source", &source_entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(!contains_entry(&source_entries, "moved.txt"));

    char source[PATH_MAX];
    char destination[PATH_MAX];
    physical_path(source, "/move_source/moved.txt");
    physical_path(destination, "/move_destination/moved.txt");
    assert(rename(source, destination) == 0);
    policy_cache_invalidate("test_external_rename");

    DirectoryEntries destination_entries = {0};
    assert(caf_readdir("/move_destination", &destination_entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(contains_entry(&destination_entries, "moved.txt"));
}

/* ctx_generation 이 바뀌면 다음 목록 조회는 이전 snapshot을 재사용하지 않는다.
   실제 ctx_watch와 같은 순서로 공유 메모리를 바꾸고 세대를 올려 검증한다. */
static void test_readdir_rechecks_context_generation(void)
{
    Context test_context = {0};
    sem_t test_semaphore;
    assert(sem_init(&test_semaphore, 0, 1) == 0);
    shm_context = &test_context;
    shm_sema = &test_semaphore;
    ctx_generation = 100;
    /* wifi 축을 신선하게 둔다 — 0 이면 갱신시간 초과로 조건과 무관하게 DENY 다 */
    test_context.wifi_updated_at = time(NULL);

    make_directory("/readdir_context");
    make_file("/readdir_context/switch.txt");
    set_policy("/readdir_context/switch.txt",
               "wifi|X|X|AA:BB:CC:DD:EE:FF|X|X|X|X|deny|true");

    DirectoryEntries before_entries = {0};
    assert(caf_readdir("/readdir_context", &before_entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(contains_entry(&before_entries, "switch.txt"));

    snprintf(test_context.Wifis[0].bssid,
             sizeof(test_context.Wifis[0].bssid),
             "%s", "AA:BB:CC:DD:EE:FF");
    test_context.Wifis[0].signal = -40;
    ctx_generation++;

    DirectoryEntries blocked_entries = {0};
    assert(caf_readdir("/readdir_context", &blocked_entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(!contains_entry(&blocked_entries, "switch.txt"));

    memset(&test_context, 0, sizeof(test_context));
    test_context.wifi_updated_at = time(NULL);   /* 값만 지우고 신선도는 유지 */
    ctx_generation++;

    DirectoryEntries after_entries = {0};
    assert(caf_readdir("/readdir_context", &after_entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(contains_entry(&after_entries, "switch.txt"));

    shm_context = NULL;
    shm_sema = NULL;
    assert(sem_destroy(&test_semaphore) == 0);
}

/* 긴 목록 도중의 문맥 변화도 다음 실제 항목부터 반영해야 한다. 첫 항목은 문맥
   전환 전이라 보이고, 부모의 WiFi deny+hide가 켜진 뒤 나머지는 숨겨져야 한다. */
static void test_readdir_refreshes_context_during_listing(void)
{
    Context test_context = {0};
    sem_t test_semaphore;
    assert(sem_init(&test_semaphore, 0, 1) == 0);
    shm_context = &test_context;
    shm_sema = &test_semaphore;
    ctx_generation = 200;
    /* wifi 축을 신선하게 둔다 — 0 이면 갱신시간 초과로 조건과 무관하게 DENY 다 */
    test_context.wifi_updated_at = time(NULL);

    make_directory("/readdir_context_mid");
    make_file("/readdir_context_mid/one.txt");
    make_file("/readdir_context_mid/two.txt");
    make_file("/readdir_context_mid/three.txt");
    make_file("/readdir_context_mid/four.txt");
    set_policy("/readdir_context_mid",
               "wifi|X|X|AA:BB:CC:DD:EE:FF|X|X|X|X|deny|true");

    mid_readdir_context = &test_context;
    mid_readdir_hook_calls = 0;
    readdir_after_first_entry_hook = switch_context_after_first_readdir_entry;

    DirectoryEntries entries = {0};
    assert(caf_readdir("/readdir_context_mid", &entries,
                       collect_entry, 0, NULL, 0) == 0);
    assert(mid_readdir_hook_calls == 1);
    assert(count_actual_entries(&entries) == 1);

    readdir_after_first_entry_hook = NULL;
    mid_readdir_context = NULL;
    shm_context = NULL;
    shm_sema = NULL;
    assert(sem_destroy(&test_semaphore) == 0);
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

static void test_direct_deny_hide_overrides_parent_show(void)
{
    make_directory("/direct_deny_hide");
    make_file("/direct_deny_hide/file.txt");
    set_policy("/direct_deny_hide", "parent|X|X|show");
    set_policy("/direct_deny_hide/file.txt",
               "child|X|X|X|X|X|X|X|deny|true");

    char action[64] = {0};
    bool matched_at_self = false;
    assert(resolve_policy("/direct_deny_hide/file.txt", action,
                          &matched_at_self) == POLICY_DENY_HIDE);
    assert(matched_at_self);
    assert(caf_getattr("/direct_deny_hide/file.txt", &(struct stat){0}, NULL) ==
           -ENOENT);
}

static void test_conditional_child_miss_continues_to_parent(void)
{
    Context test_context = {0};
    sem_t test_semaphore;
    assert(sem_init(&test_semaphore, 0, 1) == 0);
    shm_context = &test_context;
    shm_sema = &test_semaphore;
    ctx_generation = 300;
    /* wifi 축을 신선하게 둔다 — 0 이면 갱신시간 초과로 조건과 무관하게 DENY 다 */
    test_context.wifi_updated_at = time(NULL);

    make_directory("/conditional_parent");
    make_file("/conditional_parent/file.txt");
    set_policy("/conditional_parent", "parent|X|X|deny");
    set_policy("/conditional_parent/file.txt",
               "child|X|X|AA:BB:CC:DD:EE:FF|X|show");

    char action[64] = {0};
    bool matched_at_self = true;
    assert(resolve_policy("/conditional_parent/file.txt", action,
                          &matched_at_self) == POLICY_DENY);
    assert(!matched_at_self);
    assert(strcmp(action, "DENY_ACCESS") == 0);

    shm_context = NULL;
    shm_sema = NULL;
    assert(sem_destroy(&test_semaphore) == 0);
}

static void test_read_cache_rejects_previous_context_generation(void)
{
    Context test_context = {0};
    sem_t test_semaphore;
    assert(sem_init(&test_semaphore, 0, 1) == 0);
    shm_context = &test_context;
    shm_sema = &test_semaphore;
    ctx_generation = 350;
    /* wifi 축을 신선하게 둔다 — 0 이면 갱신시간 초과로 조건과 무관하게 DENY 다 */
    test_context.wifi_updated_at = time(NULL);

    make_file("/read_context.txt");
    set_policy("/read_context.txt",
               "wifi|X|X|AA:BB:CC:DD:EE:FF|X|deny");
    assert(read_policy_status("/read_context.txt", NULL, 0) == POLICY_ALLOW);
    assert(read_policy_status("/read_context.txt", NULL, 0) == POLICY_ALLOW);

    snprintf(test_context.Wifis[0].bssid,
             sizeof(test_context.Wifis[0].bssid),
             "%s", "AA:BB:CC:DD:EE:FF");
    test_context.Wifis[0].signal = -40;
    ctx_generation++;
    assert(read_policy_status("/read_context.txt", NULL, 0) == POLICY_DENY);

    shm_context = NULL;
    shm_sema = NULL;
    assert(sem_destroy(&test_semaphore) == 0);
}

static void test_policy_invalidation_changes_next_cached_decision(void)
{
    make_directory("/policy_change");
    make_file("/policy_change/file.txt");
    set_policy("/policy_change", "before|X|X|deny");

    char action[64] = {0};
    assert(resolve_policy("/policy_change/file.txt", action, NULL) == POLICY_DENY);
    memset(action, 0, sizeof(action));
    assert(resolve_policy("/policy_change/file.txt", action, NULL) == POLICY_DENY);

    set_policy("/policy_change", "after|X|X|show");
    memset(action, 0, sizeof(action));
    assert(resolve_policy("/policy_change/file.txt", action, NULL) == POLICY_SHOW);
    assert(strcmp(action, "SHOW_ALLOW") == 0);
}

static void test_successful_rename_invalidates_inherited_route(void)
{
    make_directory("/rename_allowed_source");
    make_directory("/rename_allowed_destination");
    make_file("/rename_allowed_source/file.txt");
    set_policy("/rename_allowed_source", "source|X|X|auto_run");
    set_policy("/rename_allowed_destination", "destination|X|X|show");

    char action[64] = {0};
    assert(resolve_policy("/rename_allowed_source/file.txt", action, NULL) ==
           POLICY_AUTO_RUN);
    assert(caf_rename("/rename_allowed_source/file.txt",
                      "/rename_allowed_destination/file.txt", 0) == 0);

    memset(action, 0, sizeof(action));
    assert(resolve_policy("/rename_allowed_destination/file.txt", action, NULL) ==
           POLICY_SHOW);
}

/* 정책 원문을 읽는다. 없으면 -1 (errno = ENODATA) */
static ssize_t read_policy(const char *path, char *buf, size_t size)
{
    char fullpath[PATH_MAX];
    physical_path(fullpath, path);
    ssize_t len = lgetxattr(fullpath, "user.cafs.policy", buf, size - 1);
    if (len >= 0) buf[len] = '\0';
    return len;
}

/* 편집기 저장 재현: 정책 없는 임시 파일이 정책 있는 원본을 rename 으로 덮어쓴다.
   원본의 정책이 결과 파일에 남아야 한다 (N41).
   덮어쓰일 파일 정책을 show 로 두는 이유 — deny/read_only 면 rename_to 검사에서
   먼저 막혀 rename_keep_policy() 까지 오지 않는다. */
static void test_rename_over_keeps_target_policy(void)
{
    make_file("/save_doc.pptx");
    set_policy("/save_doc.pptx", "keep|X|X|show");
    make_file("/lu_save.tmp");                     /* 편집기가 만든 임시 파일 — 정책 없음 */

    assert(caf_rename("/lu_save.tmp", "/save_doc.pptx", 0) == 0);

    char buf[128];
    assert(read_policy("/save_doc.pptx", buf, sizeof(buf)) > 0);
    assert(strcmp(buf, "keep|X|X|show") == 0);
}

/* 들어오는 파일에 자기 정책이 있으면 그 정책이 이긴다 (mv 보호A 보호B). */
static void test_rename_over_prefers_source_policy(void)
{
    make_file("/keep_target.txt");
    set_policy("/keep_target.txt", "target|X|X|show");
    make_file("/keep_source.txt");
    set_policy("/keep_source.txt", "source|X|X|show");

    assert(caf_rename("/keep_source.txt", "/keep_target.txt", 0) == 0);

    char buf[128];
    assert(read_policy("/keep_target.txt", buf, sizeof(buf)) > 0);
    assert(strcmp(buf, "source|X|X|show") == 0);
}

/* 덮어쓰이는 파일에 정책이 없으면 아무것도 붙지 않는다 (평범한 rename). */
static void test_rename_over_unprotected_target_adds_nothing(void)
{
    make_file("/plain_target.txt");
    make_file("/plain_source.txt");

    assert(caf_rename("/plain_source.txt", "/plain_target.txt", 0) == 0);

    char buf[128];
    assert(read_policy("/plain_target.txt", buf, sizeof(buf)) == -1);
    assert(errno == ENODATA);
}

static void test_external_generation_invalidates_next_access(void)
{
    make_directory("/external_generation");
    make_file("/external_generation/file.txt");
    set_policy("/external_generation", "before|X|X|deny");

    physical_path(policy_generation_file, "/policy-generation");
    observed_policy_generation_initialized = false;
    publish_generation_token("COMMITTED:before\n");

    char action[64] = {0};
    assert(resolve_policy("/external_generation/file.txt", action, NULL) ==
           POLICY_DENY);

    char fullpath[PATH_MAX];
    physical_path(fullpath, "/external_generation");
    const char *replacement = "after|X|X|show";
    assert(lsetxattr(fullpath, "user.cafs.policy", replacement,
                     strlen(replacement), 0) == 0);
    publish_generation_token("COMMITTED:after\n");

    memset(action, 0, sizeof(action));
    assert(resolve_policy("/external_generation/file.txt", action, NULL) ==
           POLICY_SHOW);
}

static char generation_failure_dir[PATH_MAX];

static void make_generation_source_unreadable(void)
{
    snprintf(policy_generation_file, sizeof(policy_generation_file), "%s",
             generation_failure_dir);
    resolve_after_traversal_hook = NULL;
}

static void test_generation_read_failure_retries_uncached(void)
{
    make_file("/generation_failure.txt");

    char action[64] = {0};
    assert(resolve_policy("/generation_failure.txt", action, NULL) == POLICY_ALLOW);

    char fullpath[PATH_MAX];
    physical_path(fullpath, "/generation_failure.txt");
    assert(lsetxattr(fullpath, "user.cafs.policy", "new|X|X|deny",
                     strlen("new|X|X|deny"), 0) == 0);

    char saved_generation_file[PATH_MAX];
    snprintf(saved_generation_file, sizeof(saved_generation_file), "%s",
             policy_generation_file);
    physical_path(generation_failure_dir, "/generation-read-failure");
    assert(mkdir(generation_failure_dir, 0700) == 0);

    resolve_after_traversal_hook = make_generation_source_unreadable;
    memset(action, 0, sizeof(action));
    assert(resolve_policy("/generation_failure.txt", action, NULL) == POLICY_DENY);
    assert(strcmp(action, "DENY_ACCESS") == 0);

    snprintf(policy_generation_file, sizeof(policy_generation_file), "%s",
             saved_generation_file);
    assert(rmdir(generation_failure_dir) == 0);
    assert(lremovexattr(fullpath, "user.cafs.policy") == 0);
    assert(unlink(fullpath) == 0);
    policy_cache_invalidate("generation_failure_test_cleanup");
}

/* 토큰 파일을 rename 없이 제자리에 덮어쓴다(inode 유지). size·시각 비교로 잡히는지 보려는 용도 */
static void overwrite_generation_token_in_place(const char *token)
{
    int fd = open(policy_generation_file, O_WRONLY | O_TRUNC);
    assert(fd >= 0);
    assert(write(fd, token, strlen(token)) == (ssize_t)strlen(token));
    assert(close(fd) == 0);
}

/* 토큰 파일이 그대로면 판정마다 stat 만 하고 내용을 다시 읽지 않는다 */
static void test_generation_unchanged_file_is_not_reread(void)
{
    physical_path(policy_generation_file, "/policy-generation");
    publish_generation_token("COMMITTED:steady\n");
    assert(policy_cache_sync_external_generation());

    unsigned long reads = generation_file_reads;
    unsigned long generation = atomic_load(&policy_generation);
    for (int i = 0; i < 5; i++) {
        assert(policy_cache_sync_external_generation());
    }
    assert(generation_file_reads == reads);
    assert(atomic_load(&policy_generation) == generation);
}

/* 같은 길이의 다른 토큰으로 rename 교체해도 다음 확인에서 무효화된다.
   (보관 fd 가 옛 inode 를 쥐고 있어 새 파일은 반드시 다른 inode 다) */
static void test_generation_same_length_replacement_invalidates(void)
{
    physical_path(policy_generation_file, "/policy-generation");
    publish_generation_token("COMMITTED:aaaa\n");
    assert(policy_cache_sync_external_generation());
    unsigned long reads = generation_file_reads;
    unsigned long generation = atomic_load(&policy_generation);

    publish_generation_token("COMMITTED:bbbb\n");
    assert(policy_cache_sync_external_generation());
    assert(generation_file_reads == reads + 1);
    assert(atomic_load(&policy_generation) > generation);

    /* 같은 내용으로 다시 교체하면 읽기는 하지만 무효화는 하지 않는다(이전과 같은 의미) */
    generation = atomic_load(&policy_generation);
    publish_generation_token("COMMITTED:bbbb\n");
    assert(policy_cache_sync_external_generation());
    assert(atomic_load(&policy_generation) == generation);
}

/* UPDATING 상태로 남으면(쓰는 중 크래시) 다시 읽지 않고도 계속 "캐시 안 씀" 이다 */
static void test_generation_updating_stays_uncached(void)
{
    physical_path(policy_generation_file, "/policy-generation");
    publish_generation_token("UPDATING:cccc\n");
    assert(!policy_cache_sync_external_generation());

    unsigned long reads = generation_file_reads;
    assert(!policy_cache_sync_external_generation());
    assert(!policy_cache_sync_external_generation());
    assert(generation_file_reads == reads);

    publish_generation_token("COMMITTED:cccc\n");
    assert(policy_cache_sync_external_generation());
}

/* 제자리 덮어쓰기(길이가 다름)도 size 비교로 잡힌다 */
static void test_generation_in_place_overwrite_is_detected(void)
{
    physical_path(policy_generation_file, "/policy-generation");
    publish_generation_token("COMMITTED:dd\n");
    assert(policy_cache_sync_external_generation());
    unsigned long generation = atomic_load(&policy_generation);

    overwrite_generation_token_in_place("COMMITTED:dddddddd\n");
    assert(policy_cache_sync_external_generation());
    assert(atomic_load(&policy_generation) > generation);
}

/* 토큰 파일이 없어지면 한 번 읽고(빈 토큰으로 무효화), 계속 없으면 다시 읽지 않는다 */
static void test_generation_missing_file_is_remembered(void)
{
    physical_path(policy_generation_file, "/policy-generation");
    publish_generation_token("COMMITTED:eeee\n");
    assert(policy_cache_sync_external_generation());
    unsigned long generation = atomic_load(&policy_generation);

    assert(unlink(policy_generation_file) == 0);
    assert(policy_cache_sync_external_generation());
    assert(atomic_load(&policy_generation) > generation);

    unsigned long reads = generation_file_reads;
    assert(policy_cache_sync_external_generation());
    assert(generation_file_reads == reads);

    /* 다시 생기면 읽는다. main 끝의 unlink 를 위해 파일을 남겨 둔다 */
    publish_generation_token("COMMITTED:ffff\n");
    assert(policy_cache_sync_external_generation());
    assert(generation_file_reads == reads + 1);
}

static void test_cache_hit_and_disabled_results_are_identical(void)
{
    make_directory("/cache_equivalence");
    make_file("/cache_equivalence/file.txt");
    set_policy("/cache_equivalence", "parent|X|X|read_only");

    char cold_action[64] = {0};
    bool cold_self = true;
    policy_cache_enabled = 0;
    int cold_status = resolve_policy("/cache_equivalence/file.txt",
                                     cold_action, &cold_self);

    char warm_action[64] = {0};
    bool warm_self = true;
    policy_cache_enabled = 1;
    policy_cache_profile_enabled = 1;
    int warm_status = resolve_policy("/cache_equivalence/file.txt",
                                     warm_action, &warm_self);
    unsigned long hits_before = atomic_load(&policy_cache_counters.route_hits);
    char hit_action[64] = {0};
    bool hit_self = true;
    int hit_status = resolve_policy("/cache_equivalence/file.txt",
                                    hit_action, &hit_self);

    assert(cold_status == POLICY_READ_ONLY);
    assert(cold_status == warm_status && warm_status == hit_status);
    assert(strcmp(cold_action, warm_action) == 0);
    assert(strcmp(warm_action, hit_action) == 0);
    assert(cold_self == warm_self && warm_self == hit_self);
    assert(atomic_load(&policy_cache_counters.route_hits) > hits_before);
    policy_cache_profile_enabled = 0;
}

static void reset_cache_boundary_state(void)
{
    policy_cache_profile_enabled = 0;
    policy_cache_destroy();
    policy_cache_lru_clock = 0;
    atomic_store(&policy_cache_counters.node_hits, 0);
    atomic_store(&policy_cache_counters.node_misses, 0);
    atomic_store(&policy_cache_counters.route_hits, 0);
    atomic_store(&policy_cache_counters.route_misses, 0);
    atomic_store(&policy_cache_counters.invalidations, 0);
    atomic_store(&policy_cache_counters.evictions, 0);
    atomic_store(&policy_cache_counters.xattr_size_lookups, 0);
    atomic_store(&policy_cache_counters.xattr_value_reads, 0);
    atomic_store(&policy_cache_counters.parsed_lines, 0);
    policy_cache_profile_enabled = 1;
}

static size_t occupied_node_slots(void)
{
    size_t count = 0;
    for (size_t i = 0; i < POLICY_NODE_CACHE_MAX_ENTRIES; i++) {
        if (policy_node_cache[i].occupied) count++;
    }
    return count;
}

static size_t occupied_route_slots(void)
{
    size_t count = 0;
    for (size_t i = 0; i < POLICY_ROUTE_CACHE_MAX_ENTRIES; i++) {
        if (policy_route_cache[i].occupied) count++;
    }
    return count;
}

static void test_cache_capacity_boundaries(void)
{
    reset_cache_boundary_state();
    unsigned long generation = atomic_load(&policy_generation);
    char path[64];

    for (size_t i = 0; i < POLICY_NODE_CACHE_MAX_ENTRIES + 1; i++) {
        snprintf(path, sizeof(path), "/node-%zu", i);
        policy_node_cache_insert(path, policy_path_hash(path), generation, NULL);
    }
    assert(occupied_node_slots() == POLICY_NODE_CACHE_MAX_ENTRIES);
    assert(policy_node_cache_find_locked("/node-0",
                                         policy_path_hash("/node-0"),
                                         generation) < 0);
    assert(policy_node_cache_find_locked("/node-512",
                                         policy_path_hash("/node-512"),
                                         generation) >= 0);
    assert(atomic_load(&policy_cache_counters.evictions) == 1);

    reset_cache_boundary_state();
    struct policy_route_snapshot route = {0};
    generation = atomic_load(&policy_generation);
    for (size_t i = 0; i < POLICY_ROUTE_CACHE_MAX_ENTRIES + 1; i++) {
        snprintf(path, sizeof(path), "/route-%zu", i);
        policy_route_cache_insert(path, policy_path_hash(path), generation, &route);
    }
    assert(occupied_route_slots() == POLICY_ROUTE_CACHE_MAX_ENTRIES);
    assert(policy_route_cache_find_locked("/route-0",
                                          policy_path_hash("/route-0"),
                                          generation) < 0);
    assert(policy_route_cache_find_locked("/route-256",
                                          policy_path_hash("/route-256"),
                                          generation) >= 0);
    assert(atomic_load(&policy_cache_counters.evictions) == 1);
    reset_cache_boundary_state();
    policy_cache_profile_enabled = 0;
}

static void test_policy_cache_parse_boundaries(void)
{
    const char *line = "r|X|X|deny\n";
    size_t line_size = strlen(line);
    char *rules = malloc(line_size * 65);
    assert(rules != NULL);
    for (size_t i = 0; i < 65; i++) {
        memcpy(rules + i * line_size, line, line_size);
    }

    bool cacheable = false;
    struct cached_policy_data *data =
        cached_policy_data_build(rules, line_size * 64, &cacheable);
    assert(data != NULL && data->parsed && data->rule_count == 64 && cacheable);
    cached_policy_data_release(data);

    data = cached_policy_data_build(rules, line_size * 65, &cacheable);
    assert(data != NULL && !data->parsed && data->rule_count == 65 && !cacheable);
    cached_policy_data_release(data);
    free(rules);

    char *blob = malloc(POLICY_CACHE_MAX_BLOB + 2);
    assert(blob != NULL);
    memset(blob, 'a', POLICY_CACHE_MAX_BLOB + 1);
    data = cached_policy_data_build(blob, POLICY_CACHE_MAX_BLOB, &cacheable);
    assert(data != NULL && cacheable);
    cached_policy_data_release(data);
    data = cached_policy_data_build(blob, POLICY_CACHE_MAX_BLOB + 1, &cacheable);
    assert(data != NULL && !cacheable);
    cached_policy_data_release(data);
    free(blob);

    char serialized[POLICY_SERIALIZED_LINE_MAX + 1];
    ParsedPolicyLine parsed;
    memset(serialized, 'a', POLICY_SERIALIZED_LINE_MAX);
    serialized[POLICY_SERIALIZED_LINE_MAX] = '\0';
    serialized[POLICY_SERIALIZED_LINE_MAX - 1] = '\0';
    assert(policy_parse_line(serialized, &parsed) == 0);
    serialized[POLICY_SERIALIZED_LINE_MAX - 1] = 'a';
    assert(policy_parse_line(serialized, &parsed) == -1);

    assert(policy_parse_line("a|b|c|d|e|f|g|h|i|j|k|l", &parsed) == 0);
    assert(policy_parse_line("a|b|c|d|e|f|g|h|i|j|k|l|m", &parsed) == -1);
}

static void test_path_max_is_fail_closed(void)
{
    char overlong[PATH_MAX + 1];
    overlong[0] = '/';
    memset(overlong + 1, 'a', PATH_MAX - 1);
    overlong[PATH_MAX] = '\0';
    char action[64] = {0};
    assert(resolve_policy(overlong, action, NULL) == POLICY_DENY);
    assert(strcmp(action, "DENY_ACCESS") == 0);
}

static void test_backing_path_max_boundary(void)
{
    size_t root_length = strlen(rootdir);
    size_t boundary_length = PATH_MAX - root_length - 1;
    assert(boundary_length + 1 < PATH_MAX);

    char path[PATH_MAX];
    path[0] = '/';
    memset(path + 1, 'a', boundary_length - 1);
    path[boundary_length] = '\0';

    char fullpath[PATH_MAX];
    assert(make_fullpath(fullpath, path) == 0);
    assert(strlen(fullpath) == PATH_MAX - 1);

    path[boundary_length] = 'a';
    path[boundary_length + 1] = '\0';
    assert(make_fullpath(fullpath, path) == -ENAMETOOLONG);
    assert(fullpath[0] == '\0');

    char action[64] = {0};
    assert(resolve_policy(path, action, NULL) == POLICY_DENY);
    assert(strcmp(action, "DENY_ACCESS") == 0);
}

static void test_route_deeper_than_1024_reaches_root_policy(void)
{
    set_policy("/", "deep-root|X|X|deny");

    char deep_path[PATH_MAX] = {0};
    for (int depth = 0; depth < 1100; depth++) {
        assert(strlen(deep_path) + 2 < sizeof(deep_path));
        strcat(deep_path, "/a");
    }

    char action[64] = {0};
    assert(resolve_policy(deep_path, action, NULL) == POLICY_DENY);
    assert(strcmp(action, "DENY_ACCESS") == 0);
    assert(lremovexattr(test_root, "user.cafs.policy") == 0);
    policy_cache_invalidate("test_remove_root_policy");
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
 * #11 — deny(숨김 아님) 폴더는 opendir 가 -EACCES 다.
 * 자기 정책·상속 둘 다. read_only 폴더는 열린다.
 */
static void test_deny_blocks_opendir(void)
{
    struct fuse_file_info fi = {0};

    make_directory("/deny_dir");
    set_policy("/deny_dir", "denydir|X|X|deny");
    assert(caf_opendir("/deny_dir", &fi) == -EACCES);          /* 자기 정책 */

    make_directory("/deny_dir/sub");
    assert(caf_opendir("/deny_dir/sub", &fi) == -EACCES);      /* 상속 */

    make_directory("/ro_dir");
    set_policy("/ro_dir", "rodir|X|X|read_only");
    assert(caf_opendir("/ro_dir", &fi) == 0);                  /* read_only 는 열린다 */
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
        "/readdir_xattr/plain.txt",
        "/readdir_priority/plain.txt",
        "/readdir_priority/shown.txt",
        "/readdir_priority/autorun.txt",
        "/readdir_priority/direct_hidden.txt",
        "/readdir_context/switch.txt",
        "/readdir_context_mid/one.txt",
        "/readdir_context_mid/two.txt",
        "/readdir_context_mid/three.txt",
        "/readdir_context_mid/four.txt",
        "/readonly_parent/file.txt",
        "/move_destination/moved.txt",
        "/conditional_parent/file.txt",
        "/policy_change/file.txt",
        "/rename_allowed_destination/file.txt",
        "/cache_equivalence/file.txt",
        "/external_generation/file.txt",
        "/direct_deny_hide/file.txt",
        "/read_context.txt",
        "/read_check/file.txt",
        "/read_ttl/file.txt",
        "/hidden_probe/secret.txt",
        "/rank_order.txt",
        "/rank_reverse.txt",
        "/three_lines.txt",
        "/xattr_hidden.txt",
        "/save_doc.pptx",          /* test_rename_over_keeps_target_policy 결과 */
        "/keep_target.txt",        /* test_rename_over_prefers_source_policy 결과 */
        "/plain_target.txt",       /* test_rename_over_unprotected_target_adds_nothing 결과 */
    };
    const char *directories[] = {
        "/deny_parent",
        "/nearest",
        "/show_child",
        "/hidden_folder",
        "/readdir_xattr",
        "/readdir_priority",
        "/readdir_context",
        "/readdir_context_mid",
        "/readonly_parent",
        "/move_source",
        "/move_destination",
        "/conditional_parent",
        "/policy_change",
        "/rename_allowed_source",
        "/rename_allowed_destination",
        "/cache_equivalence",
        "/external_generation",
        "/direct_deny_hide",
        "/read_check",
        "/read_ttl",
        "/hidden_probe",
        "/deny_dir/sub",   /* test_deny_blocks_opendir — 하위 폴더를 부모보다 먼저 지운다 */
        "/deny_dir",
        "/ro_dir",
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
    test_direct_deny_hide_overrides_parent_show();
    test_deny_hide_directory_listing_rules();
    test_readdir_rechecks_parent_xattr_between_calls();
    test_readdir_preserves_child_policy_priority();
    test_readdir_rechecks_parent_after_rename();
    test_readdir_rechecks_context_generation();
    test_readdir_refreshes_context_during_listing();
    test_read_only_parent_blocks_modifying_callbacks();
    test_conditional_child_miss_continues_to_parent();
    test_read_cache_rejects_previous_context_generation();
    test_policy_invalidation_changes_next_cached_decision();
    test_successful_rename_invalidates_inherited_route();
    test_rename_over_keeps_target_policy();
    test_rename_over_prefers_source_policy();
    test_rename_over_unprotected_target_adds_nothing();
    test_external_generation_invalidates_next_access();
    test_generation_read_failure_retries_uncached();
    test_generation_unchanged_file_is_not_reread();
    test_generation_same_length_replacement_invalidates();
    test_generation_updating_stays_uncached();
    test_generation_in_place_overwrite_is_detected();
    test_generation_missing_file_is_remembered();
    test_cache_hit_and_disabled_results_are_identical();
    test_cache_capacity_boundaries();
    test_policy_cache_parse_boundaries();
    test_backing_path_max_boundary();
    test_path_max_is_fail_closed();
    test_route_deeper_than_1024_reaches_root_policy();
    test_read_is_blocked_when_context_changes();
    test_read_cache_expires_without_generation_change();
    test_hide_blocks_getattr_and_opendir();
    test_deny_blocks_opendir();
    test_deny_hide_wins_regardless_of_order();
    test_context_snapshot_is_atomic();
    test_context_snapshot_is_taken_once_per_node();
    test_policy_xattr_is_hidden_from_mount();
    test_room_judge_keeps_state_in_between();

    assert(unlink(policy_generation_file) == 0);
    cleanup();
    puts("PASS: FUSE inheritance and callback tests");
    return 0;
}
