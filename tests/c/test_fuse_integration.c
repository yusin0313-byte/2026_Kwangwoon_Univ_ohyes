/*
 * QA-LEVEL: L1
 * QA-WHAT:  실제 xattr 로 폴더 상속·우선순위·변경 콜백 차단
 * QA-NEEDS: 리눅스(xattr). 마운트는 불필요
 * QA-RUN:   make test-c
 * QA-COVERS: E1 E2 E3 E8~E11 E14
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

static void cleanup(void)
{
    const char *files[] = {
        "/deny_parent/file.txt",
        "/nearest/file.txt",
        "/show_child/file.txt",
        "/multi.txt",
        "/hidden_folder/secret.txt",
        "/readonly_parent/file.txt",
    };
    const char *directories[] = {
        "/deny_parent",
        "/nearest",
        "/show_child",
        "/hidden_folder",
        "/readonly_parent",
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

    cleanup();
    puts("PASS: FUSE inheritance and callback tests");
    return 0;
}
