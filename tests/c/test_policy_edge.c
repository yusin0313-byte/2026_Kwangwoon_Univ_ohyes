/*
 * test_policy_edge.c — 정책 파서·판정의 경계값과 실패 모드
 *
 * QA-LEVEL: L1
 * QA-WHAT:  정책 파서·판정의 경계값과 실패 모드 (알려진 결함 감시)
 * QA-NEEDS: 리눅스(xattr). 마운트는 불필요
 * QA-RUN:   make test-c
 * QA-COVERS: D9 D10 D11 E6 E26 F-12
 *
 * 무엇을 보나
 *   매트릭스 사각지대 중 `policy_eval.c` / `fuse_passthrough.c` 의 정책 판정
 *   경계에 해당하는 것들이다.
 *
 *     D9   빈 필드가 있으면 필드가 밀린다            (F-10)
 *     D10  정책이 4096B 를 넘으면 전부 무시된다      (F-2, fail-open)
 *     D11  미지원 필드 수가 조용히 짧은 분기로 격하  (2026-08-14 발견)
 *     E6   시간 조회 실패 시 fail-open               (F-9)
 *     E26  낡음 마스크 — read 판정 캐시 무효화의 근거   (2026-09-20 추가)
 *     +    F-12  `start=9, end=X` 는 영구히 매칭되지 않는다
 *
 * 왜 여기 모았나
 *   넷 다 **"판정을 못 하거나 안 하면 통과시킨다"** 는 같은 성질이다.
 *   보안 시스템에서 가장 나쁜 방향이라 한자리에서 감시한다.
 *
 * 왜 assert 를 안 쓰나
 *   여기 있는 것 대부분은 **이미 알려진 결함**이다. 올바른 동작을 assert 하면
 *   `make test` 가 매번 죽어서 아무도 안 돌리게 된다. 그래서 e2e 의
 *   `qa_known_fail` 과 같은 방식을 쓴다 —
 *
 *     지금 동작 == 결함  →  KNOWN-FAIL 로 세고 넘어간다 (종료 코드에 영향 없음)
 *     지금 동작 == 기대  →  ★ FIXED 로 알린다. 고친 사람이 이 파일을 갱신한다
 *     둘 다 아님          →  FAIL. 예상치 못한 동작이라 사람이 봐야 한다
 *
 *   **FAIL 0 이면 통과다.**
 *
 * 빌드
 *   make -C tests/c test_policy_edge && ./tests/c/test_policy_edge
 */

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <unistd.h>

/* 데몬 구현을 그대로 끌어와 마운트 없이 내부 함수를 부른다.
 * test_fuse_integration.c 와 같은 방식이다. */
#define main caafs_daemon_embedded_main
#include "../../src/fuse_passthrough.c"
#undef main

/* 신선도 관문을 통과하는 문맥을 만든다.
 *
 * 이 파일의 검사는 대부분 조건이 전부 X 라 문맥이 필요 없다(관문은 정책이
 * **실제로 참조하는 축**만 본다). 그런데 D9-3 은 빈 필드로 자리가 밀리면서
 * device 조건이 생기는 경우라 관문을 탄다. 그때 문맥을 NULL 로 넘기면
 * 파서 결함이 아니라 관문에 먼저 걸려(CONTEXT_TIMEOUT) 결함의 실제 증상을
 * 못 본다. 데몬은 신선한 문맥을 주므로 이쪽이 실환경과 같다. */
static Context fresh_context(void)
{
    Context context = {0};
    time_t now = time(NULL);

    context.bt_updated_at = now;
    context.connected_bt_updated_at = now;
    context.wifi_updated_at = now;
    context.connected_wifi_updated_at = now;
    context.process_updated_at = now;
    context.gateway_updated_at = now;
    context.device_updated_at = now;

    return context;
}

/*===========================================================================
 * 집계
 *===========================================================================*/

static int n_pass = 0;
static int n_known = 0;
static int n_fixed = 0;
static int n_fail = 0;
static int n_skip = 0;

static const char *status_name(int status)
{
    switch (status) {
        case POLICY_ALLOW:     return "ALLOW";
        case POLICY_HIDE:      return "HIDE";
        case POLICY_DENY:      return "DENY";
        case POLICY_READ_ONLY: return "READ_ONLY";
        case POLICY_DENY_HIDE: return "DENY_HIDE";
        case POLICY_SHOW:      return "SHOW";
        case POLICY_AUTO_RUN:  return "AUTO_RUN";
        default:               return "???";
    }
}

/* 정상 동작을 기대하는 검사 — 어긋나면 실패로 센다. */
static void expect(const char *id, const char *what, int actual, int expected)
{
    if (actual == expected) {
        printf("  [o] %-8s %s  → %s\n", id, what, status_name(actual));
        n_pass++;
        return;
    }
    printf("  [X] %-8s %s\n", id, what);
    printf("            지금: %s(%d)   기대: %s(%d)\n",
           status_name(actual), actual, status_name(expected), expected);
    n_fail++;
}

/* 낡음 마스크 비교. expect() 는 PolicyStatus 이름으로 찍으므로 비트값에는 못 쓴다. */
static void expect_mask(const char *id, const char *what,
                        unsigned int actual, unsigned int expected)
{
    if (actual == expected) {
        printf("  [o] %-8s %s  → 0x%02x\n", id, what, actual);
        n_pass++;
        return;
    }
    printf("  [X] %-8s %s\n", id, what);
    printf("            지금: 0x%02x   기대: 0x%02x\n", actual, expected);
    n_fail++;
}

/*
 * 알려진 결함을 감시한다.
 *
 *   defect   = 지금의(잘못된) 동작
 *   expected = 고쳐졌을 때의 동작
 *
 * 셋 중 어느 값도 아니면 FAIL 로 센다 — "다른 방식으로 바뀌었다" 는 뜻이라
 * 사람이 확인해야 한다.
 */
static void known_defect(const char *id, const char *what,
                         int actual, int defect, int expected)
{
    if (actual == defect) {
        printf("  [KNOWN-FAIL] %-8s %s\n", id, what);
        printf("            지금: %s(%d)   고쳐지면: %s(%d)\n",
               status_name(actual), actual, status_name(expected), expected);
        n_known++;
        return;
    }
    if (actual == expected) {
        printf("  [* FIXED]    %-8s %s\n", id, what);
        printf("            %s 가 됐다. 이 파일의 해당 케이스를 expect() 로 바꿔라\n",
               status_name(actual));
        n_fixed++;
        return;
    }
    printf("  [X] %-8s %s — 예상치 못한 동작\n", id, what);
    printf("            지금: %s(%d)   결함일 때: %s(%d)   고쳐지면: %s(%d)\n",
           status_name(actual), actual,
           status_name(defect), defect,
           status_name(expected), expected);
    n_fail++;
}

static void skip(const char *id, const char *what, const char *why)
{
    printf("  [-] %-8s %s — SKIP: %s\n", id, what, why);
    n_skip++;
}

static void section(const char *title)
{
    printf("\n%s\n", title);
    printf("------------------------------------------------------------\n");
}

/*===========================================================================
 * 시험용 파일 (xattr 이 필요한 케이스에서만 쓴다)
 *===========================================================================*/

static char test_root[PATH_MAX];

static void physical_path(char out[PATH_MAX], const char *path)
{
    int written = snprintf(out, PATH_MAX, "%s%s", test_root, path);
    assert(written > 0 && written < PATH_MAX);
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

/* 성공하면 0, 실패하면 errno */
static int try_set_policy(const char *path, const char *policy)
{
    char fullpath[PATH_MAX];
    physical_path(fullpath, path);
    if (lsetxattr(fullpath, "user.cafs.policy", policy, strlen(policy), 0) == 0) {
        return 0;
    }
    return errno;
}

static void remove_file(const char *path)
{
    char fullpath[PATH_MAX];
    physical_path(fullpath, path);
    unlink(fullpath);
}

/*===========================================================================
 * D9 — 빈 필드가 있으면 필드가 밀린다 (F-10)
 *
 * `strtok_r` 는 연속된 구분자를 하나로 본다. 그래서 `a||b` 를 2개로 쪼갠다.
 * 정식 9필드 정책에서 조건 하나를 빈 값으로 두면 필드가 통째로 한 칸씩 밀려
 * **엉뚱한 값이 action 으로 읽힌다.**
 *
 *   의도  r|X|X| (wifi 없음) |X|X|X|X|deny     ← 9필드
 *   실제  r, X, X, X, X, X, X, deny            ← 8개로 파싱
 *         → 8필드 분기로 떨어져 action 이 "X" 가 된다 → ALLOW
 *
 * 정책 작성 UI 는 빈 값을 `X` 로 채우므로 웹에서는 잘 안 나온다.
 * **손으로 setfattr 하거나 옛 정책을 옮겨올 때** 터진다.
 *===========================================================================*/

static void test_d9_empty_field_shifts_parsing(void)
{
    section("D9 — 빈 필드로 파싱이 밀린다 (F-10)");

    /* 기준: 빈 필드가 없으면 정상이다. 이게 깨지면 아래 비교가 의미 없다. */
    expect("D9-0", "빈 필드 없는 9필드 정책",
           policy_eval_line("r|X|X|X|X|X|X|X|deny", 12, NULL, NULL, 0),
           POLICY_DENY);

    /* wifi 자리를 비운다 — 의도는 "wifi 무제약 + deny" */
    known_defect("D9-1", "wifi 필드가 비어 있다  r|X|X||X|X|X|X|deny",
                 policy_eval_line("r|X|X||X|X|X|X|deny", 12, NULL, NULL, 0),
                 POLICY_ALLOW,   /* 밀려서 action 이 "X" 가 된다 */
                 POLICY_DENY);

    /*
     * 빈 필드를 **두 개** 비우면 오히려 맞는다.
     *
     *   r|X|X|||X|X|X|deny  →  7개로 파싱  →  7필드 분기
     *   → action=parts[6]="deny" 가 우연히 제자리에 온다
     *
     * **이게 D9 에서 가장 나쁜 부분이다.** 빈 필드 개수에 따라 되기도 하고
     * 안 되기도 한다. 규칙이 없으니 사람이 예측할 수 없다.
     */
    expect("D9-2", "wifi·bt 둘 다 비면 우연히 맞는다  r|X|X|||X|X|X|deny",
           policy_eval_line("r|X|X|||X|X|X|deny", 12, NULL, NULL, 0),
           POLICY_DENY);

    /*
     * 10필드에서 하나를 비우면 9개로 파싱되어 **9필드 분기**로 간다.
     * 그러면 자리가 통째로 하나씩 밀린다 —
     *
     *   device  ← "read_only"   (action 이 device 조건으로 읽힘)
     *   action  ← "true"        (option 이 action 으로 읽힘)
     *
     * action 이 "true" 라 아무 액션에도 안 걸리고, 게다가 device 조건이
     * 붙어버려 어차피 불일치한다. **정책이 조용히 사라진다.**
     */
    /* 밀린 결과 device 조건이 생기므로 신선한 문맥이 필요하다 — 위 fresh_context() 주석 참조 */
    Context context = fresh_context();
    known_defect("D9-3", "10필드에서 하나 비면 action·device 가 밀린다",
                 policy_eval_line("r|X|X||X|X|X|X|read_only|true", 12, &context, NULL, 0),
                 POLICY_ALLOW,
                 POLICY_READ_ONLY);
}

/*===========================================================================
 * D11 — 미지원 필드 수가 조용히 격하된다
 *
 * 파서는 4 / 6 / 7 / 8 / 9 / 10 필드만 안다. **5필드는 모른다.**
 * 그런데 거부하지 않고 `rule|start|end|action` 4필드 분기로 떨어진다.
 *
 *   의도  r|9|18|deny|true      ← "9~18시에 deny + hide"
 *   실제  action=deny, option 은 아예 안 읽힘 → hide 를 잃는다
 *
 * **경고도 로그도 없다.** 정책은 살아 있는 것처럼 보이는데 숨김만 사라진다.
 *===========================================================================*/

static void test_d11_unsupported_field_count_degrades(void)
{
    section("D11 — 미지원 필드 수(5필드)가 조용히 격하된다");

    /* 기준: 지원하는 필드 수는 정상이다 */
    expect("D11-0", "4필드 legacy",
           policy_eval_line("r|9|18|deny", 12 * 60, NULL, NULL, 0),
           POLICY_DENY);
    expect("D11-0b", "10필드 정식 포맷 + hide",
           policy_eval_line("r|9|18|X|X|X|X|X|deny|true", 12 * 60, NULL, NULL, 0),
           POLICY_DENY_HIDE);

    /* 5필드 — option 이 통째로 무시되어 hide 를 잃는다 */
    known_defect("D11-1", "5필드  r|9|18|deny|true  (hide 상실)",
                 policy_eval_line("r|9|18|deny|true", 12 * 60, NULL, NULL, 0),
                 POLICY_DENY,        /* hide 가 빠진 채 살아남는다 */
                 POLICY_DENY_HIDE);

    /*
     * 5필드의 다른 모양 — 조건 하나 + action.
     * 4필드 분기로 떨어져 **조건이 action 으로 읽힌다.**
     */
    known_defect("D11-2", "5필드  r|9|18|X|deny  (조건이 action 자리로)",
                 policy_eval_line("r|9|18|X|deny", 12 * 60, NULL, NULL, 0),
                 POLICY_ALLOW,       /* action 이 "X" 가 되어 아무것도 안 한다 */
                 POLICY_DENY);

    /* 11필드 — 11번째는 weekdays 다(2026-08-27 추가). 웹 UI 가 만드는 최대 형태이며,
       policy_eval_line() 은 iso_weekday 를 1 로 고정해 넘기므로 요일 조건도 1 로 둔다. */
    expect("D11-3", "11필드(option+weekdays)가 그대로 읽힌다",
           policy_eval_line("r|9|18|X|X|X|X|X|deny|true|1", 12 * 60, NULL, NULL, 0),
           POLICY_DENY_HIDE);
    expect("D11-4", "11번째 잘못된 요일 필드는 매칭하지 않는다",
           policy_eval_line("r|9|18|X|X|X|X|X|deny|true|extra", 12 * 60, NULL, NULL, 0),
           POLICY_ALLOW);
}

/*===========================================================================
 * F-12 — `start=9, end=X` 는 영구히 매칭되지 않는다
 *
 * `hour_matches_ranges()` 는 start 가 `X` 면 "무제약" 으로 통과시키지만,
 * end 가 `X` 면 **무조건 0(불일치)** 을 반환한다. 비대칭이다.
 *
 *   "9시부터 계속" 을 표현하려다 `9|X` 로 쓰면 정책이 죽는다.
 *===========================================================================*/

static void test_f12_open_ended_time_range_never_matches(void)
{
    section("F-12 — 끝이 열린 시간 범위");

    expect("F12-0", "양쪽 X 는 무제약",
           policy_eval_line("r|X|X|deny", 12, NULL, NULL, 0),
           POLICY_DENY);

    known_defect("F12-1", "시작만 지정  r|9|X|deny  (9시 이후 계속)",
                 policy_eval_line("r|9|X|deny", 12 * 60, NULL, NULL, 0),
                 POLICY_ALLOW,   /* end 가 X 면 무조건 불일치 */
                 POLICY_DENY);
}

/*===========================================================================
 * E6 — 시간 조회 실패 시 fail-open (F-9)
 *
 * `get_current_hour()` 가 실패하면(`localtime()` 이 NULL) `evaluate_policy_node`
 * 는 **그 노드의 정책 전체를 무시**하고 ALLOW 를 돌려준다
 * (`fuse_passthrough.c:480`).
 *
 * `localtime()` 실패를 테스트에서 강제할 방법이 없다 — 그래서 여기서는
 * **그 판단이 어디에 있는지**만 못 박는다.
 * 파서는 음수 시각을 받아도 시간 조건이 `X` 면 그대로 매칭한다.
 * 즉 **fail-open 은 파서의 한계가 아니라 데몬의 선택이다.**
 * 고칠 자리도 데몬이다.
 *===========================================================================*/

static void test_e6_time_lookup_failure_is_a_daemon_decision(void)
{
    section("E6 — 시간 조회 실패 시 fail-open (F-9)");

    /* 시간 조건이 X 면 시각을 보지 않는다 — 잘못된 시각이어도 정책은 그대로 적용된다
       (fail-close. 시간과 무관한 정책이 시계 오류로 풀리면 안 된다).
       데몬은 이 값을 넘기지 않는다 — fuse_passthrough.c:526 이 0시 0분·월요일(iso 1)로
       초기화하고, 시각 조회가 실패해도 로그만 남긴 채 그 값으로 계속 평가한다. */
    expect("E6-1", "시각=-1 이어도 시간 무제약 정책은 적용된다",
           policy_eval_line("r|X|X|X|X|X|X|X|deny", -1, NULL, NULL, 0),
           POLICY_DENY);

    /* 시간 조건이 있으면 음수 시각은 당연히 불일치 */
    expect("E6-2", "시간 조건이 있으면 시각=-1 은 불일치",
           policy_eval_line("r|9|18|X|X|X|X|X|deny", -1, NULL, NULL, 0),
           POLICY_ALLOW);

    skip("E6-3", "localtime() 실패 시 노드 정책 전체 무시",
         "localtime() 실패를 강제할 수 없다. fuse_passthrough.c:480 코드 검토로만 확인");
}

/*===========================================================================
 * D10 — 정책이 4096B 를 넘으면 전부 무시된다 (F-2, fail-open)
 *
 * `evaluate_policy_node()` 는 `char policy_buf[4096]` 에 xattr 을 읽는다
 * (`fuse_passthrough.c:459`). 값이 그보다 크면 `lgetxattr` 이 `ERANGE` 로
 * 실패하고, 코드는 `result <= 0` 을 "정책 없음" 으로 보아 **ALLOW** 를 준다.
 *
 *   정책이 늘어나다 어느 순간 조용히 보호가 통째로 풀린다.
 *
 * 파일시스템이 큰 xattr 자체를 거부할 수도 있다(ext4 는 보통 한 블록).
 * 그러면 이 결함에 도달할 수 없으므로 SKIP 으로 남긴다 — **환경 차이지
 * 통과가 아니다.**
 *===========================================================================*/

/*
 * 채움용 줄의 액션은 **`auto_run` 이어야 한다.**
 *
 * `evaluate_policy_node()` 는 한 노드의 여러 줄 중 위험도가 가장 높은 것을 고른다
 * (`policy_severity()`: show 4 > deny/hide 3 > read_only 2 > auto_run 1).
 * 처음엔 `show` 로 채웠다가 **채움용 줄이 마지막 deny 를 이겨** 테스트가 실패했다.
 * `show` 는 "명시적 허용 override" 라 그게 설계상 맞는 동작이다 — 채움재로 쓰면 안 된다.
 *
 * `auto_run` 은 가장 낮아서 마지막 줄이 잘리면 AUTO_RUN, 살아 있으면 DENY 가 되어
 * 판정이 깔끔하게 갈린다.
 */
static void fill_policy_lines(char *buf, size_t size, size_t target, const char *last)
{
    size_t used = 0;
    int line = 0;
    while (used < target && line < 500) {
        int written = snprintf(buf + used, size - used,
                               "pad%03d|X|X|X|X|X|X|X|auto_run\n", line++);
        if (written <= 0 || (size_t)written >= size - used) break;
        used += (size_t)written;
    }
    snprintf(buf + used, size - used, "%s", last);
}
/*
 * 2026-08-23 실측 — **ext4 에서는 D10-1 에 도달할 수 없다.**
 *
 *   6000B 정책을 setfattr 하면 ENOSPC(28) 로 거부된다.
 *   ext4 는 xattr 하나가 보통 한 블록(4KB)을 못 넘기 때문이다.
 *
 * 그래서 F-2 의 fail-open 경로는 이 파일시스템에서 **실행되지 않는다.**
 * 대신 **다른 증상**이 먼저 나온다 —
 *
 *   정책이 4096B 에 가까워지면 저장 자체가 실패한다.
 *   `POST /api/policy` 가 500 을 뱉을 것이고, 사용자에겐 "정책이 안 걸린다" 로 보인다.
 *
 * **이쪽이 실제로 만나게 될 문제다.** api_server 가 ENOSPC 를 어떻게 다루는지는
 * 아직 아무도 안 봤다(매트릭스 F4 는 성공 경로만 본다).
 */

static void test_d10_oversized_policy_fails_open(void)
{
    section("D10 — 정책이 4096B 를 넘으면 (F-2, fail-open)");

    char big[16384];
    const char *deny_line = "r_deny|X|X|X|X|X|X|X|deny";

    /* evaluate_policy_node() 는 out_action 에 NULL 검사가 없다
     * (`fuse_passthrough.c:541` 이 그대로 snprintf 한다). 반드시 버퍼를 준다. */
    char action[64];

    /* --- 기준: 버퍼 안에 들어가는 크기면 마지막 줄까지 살아 있다 ---------- */
    make_file("/edge_small.txt");
    fill_policy_lines(big, sizeof(big), 3000, deny_line);

    int err = try_set_policy("/edge_small.txt", big);
    if (err != 0) {
        skip("D10-0", "3000B 정책이 살아 있는가", strerror(err));
    } else {
        memset(action, 0, sizeof(action));
        int status = evaluate_policy_node("/edge_small.txt", action);
        expect("D10-0", "3000B 정책의 마지막 줄이 살아 있다", status, POLICY_DENY);
    }
    remove_file("/edge_small.txt");

    /* --- 결함: 버퍼를 넘기면 통째로 무시된다 ------------------------------ */
    make_file("/edge_big.txt");
    fill_policy_lines(big, sizeof(big), 6000, deny_line);

    err = try_set_policy("/edge_big.txt", big);
    if (err != 0) {
        /* ENOSPC / E2BIG — 파일시스템이 큰 xattr 을 거부했다 */
        skip("D10-1", "6000B 정책이면 전부 무시된다",
             "파일시스템이 큰 xattr 을 거부한다. 이 환경에서는 결함에 도달할 수 없다");
        printf("            (errno=%d %s — ext4 는 보통 xattr 하나가 한 블록을 못 넘는다)\n",
               err, strerror(err));
    } else {
        memset(action, 0, sizeof(action));
        int status = evaluate_policy_node("/edge_big.txt", action);
        known_defect("D10-1", "6000B 정책 — deny 줄이 있는데도",
                     status,
                     POLICY_ALLOW,   /* lgetxattr ERANGE → 정책 없음 취급 */
                     POLICY_DENY);
    }
    remove_file("/edge_big.txt");

    /* --- 한 줄이 4096B 를 넘는 경우 ---------------------------------------
     * `policy_eval_line()` 도 자체 버퍼가 4096 이다(`policy_eval.c:176`).
     * 조건 필드가 아주 길면 action 이 잘려 나간다. */
    static char long_line[6000];
    size_t used = (size_t)snprintf(long_line, sizeof(long_line), "r|X|X|");
    while (used < 5000) {
        long_line[used++] = 'A';
    }
    long_line[used] = '\0';
    snprintf(long_line + used, sizeof(long_line) - used, "|X|X|X|X|deny");

    known_defect("D10-2", "한 줄이 4096B 를 넘으면 action 이 잘린다",
                 policy_eval_line(long_line, 12, NULL, NULL, 0),
                 POLICY_ALLOW,
                 POLICY_DENY);
}

/*===========================================================================
 * main
 *===========================================================================*/

/*===========================================================================
 * E26 — 낡음 마스크
 *
 * `read` 판정 캐시는 (문맥 세대, 경로) 로만 유효성을 따지는데, 판정은 문맥 값
 * 외에 **신선도**에도 의존한다. ctx_watch() 가 매 주기 이 마스크를 계산해
 * 직전과 다르면 세대를 올리는 것이 그 연결 고리다(fuse_passthrough.c:340).
 *
 * 여기서 보는 것은 마스크 자체의 정확성이다 — 축이 밀리거나 임계가 어긋나면
 * 캐시가 엉뚱한 때 무효화되거나, 더 나쁘게는 낡았는데도 안 올라간다.
 *===========================================================================*/
static void test_e26_stale_mask(void)
{
    section("E26 — 낡음 마스크 (read 캐시 무효화의 근거)");

    time_t now = time(NULL);
    Context context;

    /* 기준: 전부 방금 갱신됐으면 낡은 축이 없다 */
    context = fresh_context();
    expect_mask("E26-0", "전 축이 신선하면 0",
                policy_context_stale_mask(&context, now), 0u);

    /* 축이 독립적으로 잡히는가 — 밀리면 엉뚱한 비트가 선다 */
    context = fresh_context();
    context.wifi_updated_at = now - 91;          /* 임계 90초 */
    expect_mask("E26-1", "wifi 만 91초 전",
                policy_context_stale_mask(&context, now), CTX_STALE_WIFI);

    context = fresh_context();
    context.process_updated_at = now - 6;        /* 임계 5초 */
    expect_mask("E26-2", "process 만 6초 전",
                policy_context_stale_mask(&context, now), CTX_STALE_PROCESS);

    /*
     * 경계값. 판정은 `difftime(now, updated_at) > timeout` 이라 **임계와 같으면
     * 아직 신선하다.** 이 경계가 밀리면 감지기가 정상인데도 주기마다 낡음으로
     * 뒤집혀 캐시가 계속 무효화된다.
     */
    context = fresh_context();
    context.process_updated_at = now - 5;
    expect_mask("E26-3", "process 가 임계와 같으면(5초) 아직 신선",
                policy_context_stale_mask(&context, now), 0u);

    /* 감지기가 한 번도 안 뜬 상태 — 0 은 "오래됨" 이 아니라 "모름" 이고 막는 쪽이다 */
    memset(&context, 0, sizeof(context));
    expect_mask("E26-4", "갱신시각이 전부 0 이면 전 축 낡음",
                policy_context_stale_mask(&context, now), CTX_STALE_ALL);

    /* 미래 시각 — 시계가 틀어졌거나 값이 깨진 것이라 믿을 근거가 없다 */
    context = fresh_context();
    context.bt_updated_at = now + 10;
    expect_mask("E26-5", "bt 가 미래면 낡음으로 친다",
                policy_context_stale_mask(&context, now), CTX_STALE_BT);

    /* connected_* 는 별도 축이다 — bt/wifi 와 같은 임계를 쓰되 비트가 다르다 */
    context = fresh_context();
    context.connected_bt_updated_at = now - 31;  /* BT 와 같은 30초 */
    context.connected_wifi_updated_at = now - 91;
    expect_mask("E26-6", "connected_bt·connected_wifi 는 독립 축",
                policy_context_stale_mask(&context, now),
                CTX_STALE_CONNECTED_BT | CTX_STALE_CONNECTED_WIFI);

    /* 스냅샷 실패 경로. 데몬은 이때 캐시를 버리고 fail-close 로 간다 */
    expect_mask("E26-7", "context 가 NULL 이면 전 축 낡음",
                policy_context_stale_mask(NULL, now), CTX_STALE_ALL);
}

int main(void)
{
    char root_template[] = "/tmp/caafs_edge_test_XXXXXX";
    char *created = mkdtemp(root_template);
    assert(created != NULL);
    snprintf(test_root, sizeof(test_root), "%s", created);
    rootdir = test_root;
    external_fd = -1;   /* 팝업 소켓을 쓰지 않는다 */

    printf("정책 파서·판정 경계값 검사\n");
    printf("============================================================\n");

    test_d9_empty_field_shifts_parsing();
    test_d11_unsupported_field_count_degrades();
    test_f12_open_ended_time_range_never_matches();
    test_e6_time_lookup_failure_is_a_daemon_decision();
    test_d10_oversized_policy_fails_open();
    test_e26_stale_mask();

    rmdir(test_root);

    printf("\n============================================================\n");
    printf("PASS %d / KNOWN-FAIL %d / FIXED %d / SKIP %d / FAIL %d\n",
           n_pass, n_known, n_fixed, n_skip, n_fail);

    if (n_fixed > 0) {
        printf("\n  * 고쳐진 항목이 있다. 이 파일의 known_defect() 를 expect() 로 바꾸고\n");
        printf("    QA/테스트_매트릭스.md 의 해당 항목을 갱신해라.\n");
    }
    if (n_fail > 0) {
        printf("\n  [X] FAIL %d — 예상치 못한 동작이다. 사람이 확인해야 한다.\n", n_fail);
        return 1;
    }

    printf("\nPASS: policy edge-case tests (KNOWN-FAIL 은 종료 코드에 영향 없음)\n");
    return 0;
}
