/*
 * SPEC-ONLY -- does not compile yet.
 *
 * Documents the expected behavior of the folder-policy priority engine
 * described in PolicyPriorityDesign.md (repo root). It assumes the
 * evaluation logic has been pulled out of src/fuse_passthrough.c into a
 * standalone policy_eval.c/policy_eval.h pair, so it can be compiled and
 * run without mounting FUSE. See "Prerequisites" below.
 *
 * fuse_passthrough.c is not touched by this file or by writing it -- the
 * extraction is a separate, deliberate step for whoever owns that file to
 * take when they implement PolicyPriorityDesign.md for real. Until then,
 * this is a checklist of "must behave this way" written as asserts.
 *
 * Prerequisites (see PolicyPriorityDesign.md for the full rationale):
 *   1. evaluate_policy_line / evaluate_policy_node / resolve_policy /
 *      severity_rank move out of fuse_passthrough.c into policy_eval.c/.h
 *      and stop being `static` so this file can call them.
 *   2. `rootdir` (currently a hardcoded "/tmp/fuse_root" constant) needs to
 *      be overridable -- e.g. `void policy_eval_set_root(const char *)` --
 *      so tests can point it at a scratch directory instead of the real
 *      backing store.
 *   3. The hide-from-listing decision that PolicyPriorityDesign.md shows
 *      inline inside caf_readdir needs to be a named, callable function:
 *        bool should_hide_from_listing(int status, bool is_directory, bool matched_at_self);
 *      instead of an anonymous boolean expression, so it's testable here.
 *
 * Status codes (PolicyPriorityDesign.md "상태 코드 확장"):
 *   0 = no match (keep walking up)      3 = READ_ONLY_MODE
 *   2 = DENY_ACCESS                     4 = DENY_ACCESS_HIDE
 *   5 = SHOW_ALLOW                      6 = AUTO_RUN_ALLOW
 *
 * Once the prerequisites exist, add a Makefile target that links this file
 * against policy_eval.c only (no libfuse, no glib) and these should pass.
 */

#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "policy_eval.h" /* does not exist yet -- see Prerequisites above */

#define XATTR_KEY "user.cafs.policy"

static char scratch_root[PATH_MAX];

/* Every test starts from a fresh temp directory so policy_eval_set_root
 * gives resolve_policy() a clean ancestor-walk floor to stop at, instead of
 * the real /tmp/fuse_root backing store. */
static void setup_scratch_root(void) {
    snprintf(scratch_root, sizeof(scratch_root), "/tmp/policy_eval_test_XXXXXX");
    char *dir = mkdtemp(scratch_root);
    assert(dir != NULL);
    policy_eval_set_root(scratch_root);
}

static void make_dir_with_policy(const char *rel_path, const char *policy_line) {
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s%s", scratch_root, rel_path);
    mkdir(full, 0755); /* parent dirs are created by earlier calls in the same test */
    if (policy_line) {
        int rc = setxattr(full, XATTR_KEY, policy_line, strlen(policy_line), 0);
        assert(rc == 0);
    }
}

static void make_file_with_policy(const char *rel_path, const char *policy_line) {
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s%s", scratch_root, rel_path);
    int fd = open(full, O_CREAT | O_WRONLY, 0644);
    assert(fd >= 0);
    close(fd);
    if (policy_line) {
        int rc = setxattr(full, XATTR_KEY, policy_line, strlen(policy_line), 0);
        assert(rc == 0);
    }
}

/* --- Scenario 1: nearest node wins, regardless of severity --------------
 * A/B/C/D, B=deny(9-18), D=show. D's own show must win even though B's
 * deny would otherwise apply -- "show" only makes sense as an escape hatch
 * from an ancestor's deny if it intercepts the walk before it reaches B. */
static void test_nearest_node_wins_over_ancestor_deny(void) {
    setup_scratch_root();
    make_dir_with_policy("/A", NULL);
    make_dir_with_policy("/A/B", "b_deny|9|18|X|X|X|X|X|deny");
    make_dir_with_policy("/A/B/C", NULL);
    make_file_with_policy("/A/B/C/D", "d_show|X|X|X|X|X|X|X|show");

    char action[64] = {0};
    bool matched_at_self = false;
    int status = resolve_policy("/A/B/C/D", action, &matched_at_self);

    assert(status == 5 /* SHOW_ALLOW */);
    assert(matched_at_self == true);
    printf("PASS: %s\n", __func__);
}

/* --- Scenario 2: an unprotected file inherits the ancestor's status
 * wholesale, hide flag included ------------------------------------------ */
static void test_unprotected_child_inherits_ancestor_hide(void) {
    setup_scratch_root();
    make_dir_with_policy("/A", NULL);
    make_dir_with_policy("/A/B", "b_deny|X|X|X|X|X|X|X|deny|true"); /* deny+hide */
    make_file_with_policy("/A/B/D", NULL); /* no policy of its own */

    char action[64] = {0};
    bool matched_at_self = false;
    int status = resolve_policy("/A/B/D", action, &matched_at_self);

    assert(status == 4 /* DENY_ACCESS_HIDE */);
    assert(matched_at_self == false); /* matched at ancestor B, not D itself */
    printf("PASS: %s\n", __func__);
}

/* --- Scenario 3: same-node severity -- deny beats read_only and show when
 * multiple lines on the SAME target all match right now ------------------ */
static void test_same_node_severity_deny_wins(void) {
    setup_scratch_root();
    make_file_with_policy(
        "/f",
        "r_show|X|X|X|X|X|X|X|show\n"
        "r_ro|X|X|X|X|X|X|X|read_only\n"
        "r_deny|X|X|X|X|X|X|X|deny"
    );

    char action[64] = {0};
    int status = resolve_policy("/f", action, NULL);

    assert(status == 2 /* DENY_ACCESS */);
    printf("PASS: %s\n", __func__);
}

/* --- Scenario 4: auto_run stops the ancestor walk just like show -------- */
static void test_auto_run_stops_ancestor_walk(void) {
    setup_scratch_root();
    make_dir_with_policy("/A", "a_deny|X|X|X|X|X|X|X|deny");
    make_file_with_policy("/A/D", "d_auto|X|X|X|X|X|X|X|auto_run");

    char action[64] = {0};
    bool matched_at_self = false;
    int status = resolve_policy("/A/D", action, &matched_at_self);

    assert(status == 6 /* AUTO_RUN_ALLOW */);
    assert(matched_at_self == true);
    printf("PASS: %s\n", __func__);
}

/* --- Scenario 5: an explicit deny on the SAME node still beats auto_run,
 * so auto_run can't silently bypass a deliberate deny on itself ---------- */
static void test_explicit_deny_beats_auto_run_same_node(void) {
    setup_scratch_root();
    make_file_with_policy(
        "/f",
        "r_auto|X|X|X|X|X|X|X|auto_run\n"
        "r_deny|X|X|X|X|X|X|X|deny"
    );

    char action[64] = {0};
    int status = resolve_policy("/f", action, NULL);

    assert(status == 2 /* DENY_ACCESS */);
    printf("PASS: %s\n", __func__);
}

/* --- Scenario 6: a folder's own hide only sets its children's default --
 * it must NOT hide the folder itself from its own parent's listing ------- */
static void test_folder_self_hide_does_not_hide_itself(void) {
    /* B carries deny+hide directly on itself -- stays visible to its parent. */
    assert(should_hide_from_listing(4 /* DENY_ACCESS_HIDE */, true, true) == false);

    /* An unprotected entry inheriting the SAME status from an ancestor
     * (matched_at_self == false) must still be hidden, file or folder. */
    assert(should_hide_from_listing(4, false, false) == true);
    assert(should_hide_from_listing(4, true, false) == true);

    /* A file's own hide still hides the file itself (unchanged behavior). */
    assert(should_hide_from_listing(4, false, true) == true);

    /* Plain deny (no hide) never hides anything from a listing. */
    assert(should_hide_from_listing(2, true, true) == false);
    assert(should_hide_from_listing(2, false, false) == false);

    printf("PASS: %s\n", __func__);
}

/* --- Scenario 7: the documented reachability gap -- an intermediate
 * folder with NO policy of its own silently swallows a nested show, even
 * though resolve_policy() on the deep target still resolves correctly if
 * it's opened directly by its full path -----------------------------------
 * A/B/C/D: B=deny+hide, C=no policy, D=show. */
static void test_reachability_gap_unmarked_intermediate_folder(void) {
    setup_scratch_root();
    make_dir_with_policy("/A", NULL);
    make_dir_with_policy("/A/B", "b_deny|X|X|X|X|X|X|X|deny|true");
    make_dir_with_policy("/A/B/C", NULL); /* no policy -- inherits B's hide */
    make_file_with_policy("/A/B/C/D", "d_show|X|X|X|X|X|X|X|show");

    /* D is still directly reachable if the caller already knows the path... */
    char action[64] = {0};
    bool matched_at_self = false;
    int d_status = resolve_policy("/A/B/C/D", action, &matched_at_self);
    assert(d_status == 5 /* SHOW_ALLOW */);
    assert(matched_at_self == true);

    /* ...but C itself is invisible in B's listing, so nobody browsing
     * normally (ls / double-click) would ever get a chance to reach D. */
    bool c_matched_at_self = false;
    int c_status = resolve_policy("/A/B/C", action, &c_matched_at_self);
    assert(c_status == 4 /* inherited DENY_ACCESS_HIDE from B */);
    assert(c_matched_at_self == false);
    assert(should_hide_from_listing(c_status, true, c_matched_at_self) == true);

    printf("PASS: %s\n", __func__);
}

/* --- Scenario 8: root path terminates instead of looping or crashing ---- */
static void test_root_path_terminates(void) {
    setup_scratch_root();
    char action[64] = {0};
    int status = resolve_policy("/", action, NULL);
    assert(status == 0); /* no policy on a fresh scratch root -> allow */
    printf("PASS: %s\n", __func__);
}

/* --- Scenario 9: severity_rank ordering, directly ------------------------ */
static void test_severity_rank_ordering(void) {
    assert(severity_rank(2) == 3); /* deny */
    assert(severity_rank(4) == 3); /* deny+hide -- same rank as plain deny */
    assert(severity_rank(3) == 2); /* read_only */
    assert(severity_rank(5) == 1); /* show */
    assert(severity_rank(6) == 1); /* auto_run -- same rank as show */
    assert(severity_rank(0) == 0);
    printf("PASS: %s\n", __func__);
}

int main(void) {
    test_nearest_node_wins_over_ancestor_deny();
    test_unprotected_child_inherits_ancestor_hide();
    test_same_node_severity_deny_wins();
    test_auto_run_stops_ancestor_walk();
    test_explicit_deny_beats_auto_run_same_node();
    test_folder_self_hide_does_not_hide_itself();
    test_reachability_gap_unmarked_intermediate_folder();
    test_root_path_terminates();
    test_severity_rank_ordering();

    printf("\nAll policy priority spec tests passed.\n");
    return 0;
}
