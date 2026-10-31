#!/usr/bin/env bash
#
# temp_check.sh — 미해결 현황 P0~P3 중 "돌리기만 하면 판정되는 것" 일괄 실행 (임시)
#
# 기준 문서: 기타/미해결_현황_2026-09-30.md  /  계획: plans/PLAN_temp_check_2026-10-28.md
#
#   절  항목            보는 것
#   1   빌드            make clean && make, make -C detector
#   2   #11·N13·회귀    make qa (FAIL 0)
#   3   #11             deny 폴더 opendir → EACCES (마운트에서 ls)
#   4   N6              공유 메모리 없이 데몬만 → 보호가 안 뚫리는가
#   5   N28             감지기 정지(낡음) → 파일 차단 + API 가 옛 값을 보여 주는가
#   6   N5·E31          공유 메모리·세마포어 선점 시 시작 거부 (sudo)
#   7   #15             수집기 없이 감지기가 뜨면 오류를 찍는가
#   8   N29             gnome-mahjongg 가 프로세스 목록 256개 상한에 잘리는가 (X 필요)
#
# 쓰는 법 (우분투, 저장소 루트, 스택은 내린 상태 — ./test.sh stop)
#   bash temp_check.sh                 전부
#   bash temp_check.sh --only 3,4,5    일부 절만
#   bash temp_check.sh --no-sudo       6절(sudo) 건너뜀
#
# 결과: QA/.artifacts/temp_check_<시각>/ (temp_check.log 에 화면 출력 전체)
# 이 스크립트는 소스를 고치지 않는다. 만드는 것은 /tmp/fuse_root/.tc_<PID>/,
# 임시 마운트 지점, 공유 메모리(/dev/shm/caafs_context·sem.caafs_sema)이고 끝에 지운다.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT" || exit 1

FAKE="$ROOT/QA/tools/fake_context.py"
OUT="$ROOT/QA/.artifacts/temp_check_$(date +%m%d_%H%M%S)"
mkdir -p "$OUT"
# 화면 출력을 로그 파일에도 남긴다
exec > >(tee -a "$OUT/temp_check.log") 2>&1

# ---------------------------------------------------------------------------
# 인자
# ---------------------------------------------------------------------------
ONLY=""
USE_SUDO=1
while [ $# -gt 0 ]; do
    case "$1" in
        --only)    shift; ONLY="${1:-}" ;;
        --no-sudo) USE_SUDO=0 ;;
        -h|--help) sed -n 2,26p "$0"; exit 0 ;;
        *) printf '[경고] 모르는 인자: %s\n' "$1" ;;
    esac
    shift
done

# 절 번호가 --only 목록에 있으면 참 (목록이 비면 전부 실행)
want() {
    [ -z "$ONLY" ] && return 0
    case ",$ONLY," in *",$1,"*) return 0 ;; esac
    return 1
}

# ---------------------------------------------------------------------------
# 집계
# ---------------------------------------------------------------------------
N_PASS=0; N_FAIL=0; N_SKIP=0
SUMMARY=()
SECTION=""

section() { SECTION="$1"; printf '\n==================== %s ====================\n' "$1"; }
pass()  { N_PASS=$((N_PASS+1)); printf '  [PASS] %s\n' "$1"; SUMMARY+=("PASS  $SECTION — $1"); }
fail()  { N_FAIL=$((N_FAIL+1)); printf '  [FAIL] %s\n' "$1"; [ -n "${2:-}" ] && printf '         %s\n' "$2"; SUMMARY+=("FAIL  $SECTION — $1"); }
skip()  { N_SKIP=$((N_SKIP+1)); printf '  [SKIP] %s\n' "$1"; SUMMARY+=("SKIP  $SECTION — $1"); }
info()  { printf '  [INFO] %s\n' "$1"; SUMMARY+=("INFO  $SECTION — $1"); }
note()  { printf '         %s\n' "$1"; }

# 터미널 제어 문자(curses 출력)를 걷어 내고 마지막 몇 줄만 보여 준다
show_tail() { sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g; s/\r/\n/g' "$1" 2>/dev/null | grep -v '^[[:space:]]*$' | tail -n "${2:-4}" | sed 's/^/         | /'; }

# ---------------------------------------------------------------------------
# 임시 마운트 헬퍼 — qa_setup 은 공유 메모리를 먼저 만들어 버려 N6 를 못 보므로 따로 둔다
# ---------------------------------------------------------------------------
TC_NAME=".tc_$$"
TC_BACK="/tmp/fuse_root/$TC_NAME"     # 백킹(뒷문) — 재료 준비는 여기에 직접
TC_MNT=""                             # 마운트 지점
TC_VIEW=""                            # 마운트(앞문) 쪽 작업 폴더
TC_PID=""
API_PID=""

tc_mount() {   # $1 = 라벨 (로그 파일 이름)
    local label="$1" i
    TC_MNT="$(mktemp -d /tmp/caafs_tc_mount_XXXXXX)"
    TC_VIEW="$TC_MNT/$TC_NAME"
    (
        cd "$OUT" || exit 1
        exec env CAAFS_LOG_FILE="$OUT/fuse_$label.log" \
            CAAFS_POLICY_GENERATION_FILE="$OUT/policy-generation" \
            "$ROOT/caafs_daemon" "$TC_MNT" -f -s
    ) >"$OUT/daemon_$label.log" 2>&1 &
    TC_PID=$!
    for i in $(seq 40); do                      # 최대 약 12초
        mountpoint -q "$TC_MNT" 2>/dev/null && return 0
        kill -0 "$TC_PID" 2>/dev/null || break
        sleep 0.3
    done
    return 1
}

tc_umount() {
    if [ -n "$TC_MNT" ] && mountpoint -q "$TC_MNT" 2>/dev/null; then
        fusermount3 -u "$TC_MNT" 2>/dev/null || fusermount -u "$TC_MNT" 2>/dev/null
    fi
    if [ -n "$TC_PID" ] && kill -0 "$TC_PID" 2>/dev/null; then
        kill -TERM "$TC_PID" 2>/dev/null; sleep 0.3; kill -KILL "$TC_PID" 2>/dev/null
    fi
    [ -n "$TC_MNT" ] && rmdir "$TC_MNT" 2>/dev/null
    TC_MNT=""; TC_PID=""
}

cleanup() {
    [ -n "$API_PID" ] && kill "$API_PID" 2>/dev/null
    tc_umount
    [ -d "$TC_BACK" ] && rm -rf "$TC_BACK"      # 우리가 만든 폴더만 지운다
}
trap cleanup EXIT INT TERM

# 백킹에 파일·정책 준비 (마운트 전에 걸어 두므로 정책 세대 토큰이 필요 없다)
mkf()  { mkdir -p "$(dirname "$TC_BACK/$1")"; printf '%s' "${2:-data}" >"$TC_BACK/$1"; }
mkd()  { mkdir -p "$TC_BACK/$1"; }
setp() { setfattr -n user.cafs.policy -v "$2" "$TC_BACK/$1"; }

# 판정 헬퍼 — 마운트 쪽 경로로 확인한다
expect_read_ok() {
    local out; out="$(cat "$TC_VIEW/$1" 2>&1)"
    if [ $? -eq 0 ]; then pass "$2"; else fail "$2" "cat: $out"; fi
}
expect_read_denied() {
    local out st; out="$(cat "$TC_VIEW/$1" 2>&1)"; st=$?
    if [ $st -ne 0 ] && printf '%s' "$out" | grep -qi 'permission denied'; then pass "$2"
    elif [ $st -eq 0 ]; then fail "$2" "열렸다 (fail-open)"
    else fail "$2" "막혔지만 사유가 다름: $out"; fi
}
expect_ls_denied() {
    local out st; out="$(ls "$TC_VIEW/$1" 2>&1)"; st=$?
    if [ $st -ne 0 ] && printf '%s' "$out" | grep -qi 'permission denied'; then pass "$2"
    elif [ $st -eq 0 ]; then fail "$2" "목록이 보였다: $(printf '%s' "$out" | tr '\n' ' ')"
    else fail "$2" "막혔지만 사유가 다름: $out"; fi
}

# ---------------------------------------------------------------------------
# 0. 사전 점검
# ---------------------------------------------------------------------------
section "0. 사전 점검"
if [ "$(uname -s)" != "Linux" ]; then
    printf '[중단] 리눅스(우분투)에서 돌려야 한다.\n'; exit 3
fi
for p in context_aggregator caafs_daemon; do
    if pgrep -x "$p" >/dev/null 2>&1; then
        printf '[중단] %s 가 떠 있다. 먼저 ./test.sh stop\n' "$p"; exit 3
    fi
done
for c in python3 setfattr getfattr mountpoint fusermount3 script timeout; do
    command -v "$c" >/dev/null 2>&1 || { printf '[중단] 필요한 명령이 없다: %s\n' "$c"; exit 3; }
done
info "결과 폴더 $OUT"

# ---------------------------------------------------------------------------
# 1. 빌드
# ---------------------------------------------------------------------------
if want 1; then
    section "1. 빌드"
    # VM 으로 옮긴 소스는 mtime 이 오래돼 make 가 건너뛸 수 있다 → clean 부터
    if make clean >"$OUT/build.log" 2>&1 && make >>"$OUT/build.log" 2>&1; then
        pass "make clean && make"
    else
        fail "make clean && make" "로그 $OUT/build.log"; show_tail "$OUT/build.log" 8
    fi
    if make -C detector >>"$OUT/build.log" 2>&1; then
        pass "make -C detector"
    else
        fail "make -C detector" "로그 $OUT/build.log"
    fi
fi

if [ ! -x "$ROOT/caafs_daemon" ]; then
    printf '[중단] caafs_daemon 이 없다. 1절(빌드)을 같이 돌려라.\n'; exit 3
fi

# ---------------------------------------------------------------------------
# 2. make qa — #11 단위 테스트(test_deny_blocks_opendir)·N13(09_sema_timeout)·전체 회귀
# ---------------------------------------------------------------------------
if want 2; then
    section "2. make qa"
    note "몇 분 걸린다. 출력은 $OUT/make_qa.log"
    if make qa >"$OUT/make_qa.log" 2>&1; then
        pass "make qa 종료 코드 0"
    else
        fail "make qa 실패" "QA/.last_report.md 와 $OUT/make_qa.log 확인"
    fi
    show_tail "$OUT/make_qa.log" 6
    # C 단위 테스트는 assert 로 죽으므로 실패 위치가 Assertion 줄에 찍힌다
    grep -n 'Assertion' "$OUT/make_qa.log" | head -3 | sed 's/^/         | /'
fi

# ---------------------------------------------------------------------------
# 3. #11 — deny 폴더는 열리지 않는다
# ---------------------------------------------------------------------------
if want 3; then
    section "3. #11 deny 폴더 opendir"
    rm -rf "$TC_BACK"; mkd ""
    python3 "$FAKE" --clear >"$OUT/ctx_3.log" 2>&1          # 조건이 전부 X 라 문맥은 비어도 된다

    mkd "d_self/sub"; mkf "d_self/a.txt"; mkf "d_self/sub/b.txt"
    setp "d_self" "t11a|X|X|deny"                           # 폴더 자신에게 deny
    mkd "dh_self"; mkf "dh_self/c.txt"
    setp "dh_self" "t11b|X|X|X|X|X|X|X|deny|true"           # 폴더 자신에게 deny+hide
    mkd "ro"; mkf "ro/d.txt"
    setp "ro" "t11c|X|X|read_only"
    mkd "plain"; mkf "plain/e.txt"

    if tc_mount "s3"; then
        expect_ls_denied "d_self"     "deny 폴더(자기 정책) ls → Permission denied"
        expect_ls_denied "d_self/sub" "deny 상속 하위 폴더 ls → Permission denied"
        expect_read_denied "d_self/a.txt" "deny 폴더 안 파일 cat → 차단 (기존 동작)"

        out="$(ls -A "$TC_VIEW/dh_self" 2>&1)"; st=$?
        if [ $st -eq 0 ] && [ -z "$out" ]; then pass "deny+hide 자기 정책 폴더 → 열리고 빈 목록 (E15 유지)"
        else fail "deny+hide 자기 정책 폴더 → 열리고 빈 목록이어야 함" "exit=$st out=$out"; fi

        out="$(ls "$TC_VIEW/ro" 2>&1)"
        if printf '%s' "$out" | grep -q 'd.txt'; then pass "read_only 폴더 ls → 열림"
        else fail "read_only 폴더 ls → 열려야 함" "$out"; fi

        out="$(ls "$TC_VIEW/plain" 2>&1)"
        if printf '%s' "$out" | grep -q 'e.txt'; then pass "정책 없는 폴더 ls → 열림"
        else fail "정책 없는 폴더 ls → 열려야 함" "$out"; fi

        if grep -q '\[BLOCK\] op=opendir' "$OUT/fuse_s3.log" 2>/dev/null; then
            pass "fuse_log 에 [BLOCK] op=opendir 기록"
        else
            fail "fuse_log 에 [BLOCK] op=opendir 없음" "$OUT/fuse_s3.log"
        fi
    else
        fail "마운트 실패" "$OUT/daemon_s3.log"; show_tail "$OUT/daemon_s3.log"
    fi
    tc_umount
fi

# ---------------------------------------------------------------------------
# 4. N6 — 수집기 없이(공유 메모리 객체 없음) 데몬만 뜬 첫 실행
# ---------------------------------------------------------------------------
if want 4; then
    section "4. N6 공유 메모리 없이 데몬만"
    rm -rf "$TC_BACK"; mkd ""
    python3 "$FAKE" --unlink >"$OUT/ctx_4.log" 2>&1
    if [ -e /dev/shm/caafs_context ]; then
        skip "/dev/shm/caafs_context 를 못 지웠다 (소유자 확인: ls -l /dev/shm/caafs_context)"
    else
        B="aa:bb:cc:dd:ee:06"
        mkf "n6/plain.txt"
        mkf "n6/deny.txt";     setp "n6/deny.txt"     "n6a|X|X|deny"
        mkf "n6/wifi_m.txt";   setp "n6/wifi_m.txt"   "n6b|X|X|$B|X|X|X|X|deny|false|mode:match"
        mkf "n6/wifi_mm.txt";  setp "n6/wifi_mm.txt"  "n6c|X|X|$B|X|X|X|X|deny|false|mode:mismatch"
        mkf "n6/show_w.txt";   setp "n6/show_w.txt"   "n6d|X|X|$B|X|X|X|X|show|mode:match"
        mkf "n6/ro.txt";       setp "n6/ro.txt"       "n6e|X|X|read_only"

        if tc_mount "s4"; then
            info "공유 메모리 객체 없이 마운트됨 (설계대로)"
            expect_read_ok     "n6/plain.txt"   "정책 없는 파일 → 열림"
            expect_read_denied "n6/deny.txt"    "무조건 deny → 차단"
            expect_read_denied "n6/wifi_m.txt"  "wifi 조건 deny(match) → 차단 (문맥 없음 = 낡음)"
            expect_read_denied "n6/wifi_mm.txt" "wifi 조건 deny(mismatch) → 차단"
            expect_read_denied "n6/show_w.txt"  "wifi 조건 show → 차단 (허용으로 새지 않음)"
            out="$( (printf 'x' >>"$TC_VIEW/n6/ro.txt") 2>&1)"
            if [ $? -ne 0 ]; then pass "read_only 쓰기 → 차단"; else fail "read_only 쓰기가 됐다" ""; fi
            if grep -q 'CONTEXT_TIMEOUT' "$OUT/fuse_s4.log" 2>/dev/null; then
                pass "fuse_log 에 CONTEXT_TIMEOUT 기록"
            else
                fail "fuse_log 에 CONTEXT_TIMEOUT 없음" "$OUT/fuse_s4.log"
            fi
        else
            fail "공유 메모리 없이 마운트 실패" "$OUT/daemon_s4.log"; show_tail "$OUT/daemon_s4.log"
        fi
        tc_umount
    fi
fi

# ---------------------------------------------------------------------------
# 5. N28 — 감지기가 죽어 옛 값이 남았을 때
# ---------------------------------------------------------------------------
if want 5; then
    section "5. N28 죽은 감지기의 옛 문맥"
    rm -rf "$TC_BACK"; mkd ""
    B="aa:bb:cc:dd:ee:28"
    python3 "$FAKE" --clear >"$OUT/ctx_5.log" 2>&1           # 데몬보다 먼저 객체를 만든다(N27)
    python3 "$FAKE" --wifi "$B" >>"$OUT/ctx_5.log" 2>&1
    # "B 가 보이는 곳에서만 열린다" — 벗어나면(또는 낡으면) 차단
    mkf "n28/inroom.txt" "inroom"
    setp "n28/inroom.txt" "n28|X|X|$B|X|X|X|X|deny|false|mode:mismatch"

    if tc_mount "s5"; then
        expect_read_ok "n28/inroom.txt" "감지기 정상(신선) → 열림"

        # 임시 API 서버 (포트 5099) — 웹 UI 가 받는 값 그대로를 본다
        API_PORT=5099
        PORT=$API_PORT CAAFS_FILE_ROOT="$TC_MNT" python3 -u src/backend/api_server.py \
            >"$OUT/api_s5.log" 2>&1 &
        API_PID=$!
        api_get() {
            python3 - "$API_PORT" <<'PY'
import json, sys, time, urllib.request
port = sys.argv[1]
d = json.load(urllib.request.urlopen(f"http://127.0.0.1:{port}/api/context", timeout=3))
w = [x.get("bssid") for x in d.get("wifi", [])]
ts = (d.get("updated_at") or {}).get("wifi") or 0
age = int(time.time() - ts) if ts else -1
print(f"{','.join(w) or '-'} {age}")
PY
        }
        api_ok=0
        for i in $(seq 20); do
            api_get >/dev/null 2>&1 && { api_ok=1; break; }
            sleep 0.5
        done

        if [ "$api_ok" -eq 1 ]; then
            read -r w1 age1 <<<"$(api_get)"
            info "신선할 때 API: wifi=$w1 갱신 후 ${age1}초"
        else
            skip "임시 API 서버가 안 떴다 (flask·posix_ipc 확인, $OUT/api_s5.log)"
        fi

        # 감지기 정지 흉내 — 값은 그대로, 갱신시각만 과거(600초 전)로
        python3 "$FAKE" --wifi "$B" --stale wifi >>"$OUT/ctx_5.log" 2>&1
        sleep 1
        expect_read_denied "n28/inroom.txt" "감지기 정지(낡음) → 옛 값이 맞아도 차단"
        if grep -q 'CONTEXT_TIMEOUT' "$OUT/fuse_s5.log" 2>/dev/null; then
            pass "fuse_log 에 CONTEXT_TIMEOUT 기록"
        else
            fail "fuse_log 에 CONTEXT_TIMEOUT 없음" "$OUT/fuse_s5.log"
        fi

        if [ "$api_ok" -eq 1 ]; then
            read -r w2 age2 <<<"$(api_get)"
            if printf '%s' "$w2" | grep -qi "$B"; then
                info "낡은 뒤 API: wifi=$w2 (옛 값 그대로), 갱신 후 ${age2}초 — updated_at 은 같이 내려간다"
            else
                info "낡은 뒤 API: wifi=$w2 (옛 값이 빠짐), 갱신 후 ${age2}초"
            fi
        fi
        kill "$API_PID" 2>/dev/null; API_PID=""

        # 프론트가 updated_at 을 쓰는지(정적 확인) — 안 쓰면 옛 값을 현재처럼 그린다
        if grep -rqs 'updated_at' src/frontend/src; then
            info "프론트 src 에 updated_at 사용처 있음 — 화면에 낡음 표시가 되는지 눈으로 확인"
        else
            info "프론트 src 에 updated_at 사용처 없음 → 웹 UI 는 옛 값을 현재처럼 보여 준다 (#33·F10)"
        fi
    else
        fail "마운트 실패" "$OUT/daemon_s5.log"; show_tail "$OUT/daemon_s5.log"
    fi
    tc_umount
    python3 "$FAKE" --unlink >>"$OUT/ctx_5.log" 2>&1
fi

# ---------------------------------------------------------------------------
# 6. N5·E31 — 이름 선점 시 시작 거부 (QA/수동_체크리스트.md §5-1 마지막 항목)
# ---------------------------------------------------------------------------
# 수집기를 tty 없이 띄우면 curses 가 실패하므로 script 로 가짜 터미널을 준다.
# 반환: 수집기 종료 코드. 124 면 timeout 까지 살아 있었다 = 시작했다.
run_agg() {   # $1 = 라벨
    script -qec "timeout 4 '$ROOT/context_aggregator'" "$OUT/agg_$1.txt" >/dev/null 2>&1
}
run_daemon_once() {   # $1 = 라벨
    local mnt rc
    mnt="$(mktemp -d /tmp/caafs_tc_e31_XXXXXX)"
    (cd "$OUT" && exec env CAAFS_LOG_FILE="$OUT/fuse_$1.log" \
        timeout 6 "$ROOT/caafs_daemon" "$mnt" -f -s) >"$OUT/daemon_$1.log" 2>&1
    rc=$?
    mountpoint -q "$mnt" 2>/dev/null && fusermount3 -u "$mnt" 2>/dev/null
    rmdir "$mnt" 2>/dev/null
    return $rc
}
shm_clean_root() { sudo rm -f /dev/shm/caafs_context /dev/shm/sem.caafs_sema; }

if want 6; then
    section "6. N5·E31 이름 선점 방지"
    if [ "$USE_SUDO" -eq 0 ]; then
        skip "--no-sudo"
    elif ! sudo -v; then
        skip "sudo 인증 실패"
    else
        python3 "$FAKE" --unlink >/dev/null 2>&1
        shm_clean_root

        # 6-1 공유 메모리 이름을 root 가 먼저 차지
        sudo sh -c 'umask 0; : > /dev/shm/caafs_context; chmod 666 /dev/shm/caafs_context'
        run_agg "e31_shm"; rc=$?
        if [ $rc -ne 0 ] && [ $rc -ne 124 ]; then pass "공유 메모리 선점 → 수집기 시작 거부 (종료 $rc)"
        else fail "공유 메모리 선점인데 수집기가 떴다 (종료 $rc)" "context_aggregator.c shm_init"; fi
        show_tail "$OUT/agg_e31_shm.txt" 3
        shm_clean_root

        # 6-2 세마포어 이름을 root 가 먼저 차지
        if sudo python3 -c 'import posix_ipc' 2>/dev/null; then
            sudo python3 -c 'import posix_ipc; posix_ipc.Semaphore("/caafs_sema", posix_ipc.O_CREAT, 0o666, 1)'
            run_agg "e31_sem"; rc=$?
            if [ $rc -ne 0 ] && [ $rc -ne 124 ]; then pass "세마포어 선점 → 수집기 시작 거부 (종료 $rc)"
            else fail "세마포어 선점인데 수집기가 떴다 (종료 $rc)" "context_aggregator.c shm_init"; fi
            show_tail "$OUT/agg_e31_sem.txt" 3
            shm_clean_root

            # 6-3 다른 계정(root) 소유 객체, 읽기 가능(666) → 데몬 거부
            sudo python3 "$FAKE" --clear >/dev/null 2>&1 && sudo chmod 666 /dev/shm/caafs_context
            run_daemon_once "e31_owner"; rc=$?
            if [ $rc -eq 1 ]; then pass "남의 소유 공유 메모리(666) → 데몬 종료 코드 1"
            else fail "남의 소유 공유 메모리(666) → 종료 코드 1 이어야 함 (실제 $rc)" "fuse_passthrough.c shm_owner_ok"; fi
            show_tail "$OUT/daemon_e31_owner.log" 2

            # 6-4 같은 객체를 600 으로 → 열 수 없음 → 데몬 거부
            sudo chmod 600 /dev/shm/caafs_context
            run_daemon_once "e31_perm"; rc=$?
            if [ $rc -eq 1 ]; then pass "열 수 없는 공유 메모리(600) → 데몬 종료 코드 1"
            else fail "열 수 없는 공유 메모리(600) → 종료 코드 1 이어야 함 (실제 $rc)" "fuse_passthrough.c shm_attach 전 검사"; fi
            show_tail "$OUT/daemon_e31_perm.log" 2
            sudo python3 "$FAKE" --unlink >/dev/null 2>&1
            shm_clean_root
        else
            skip "root 파이썬에 posix_ipc 가 없어 6-2~6-4 건너뜀 (sudo pip3 install posix_ipc)"
        fi

        # 6-5 정상 기동 — 소켓·공유 메모리 권한
        rm -f /tmp/aggregator_sock.sock 2>/dev/null
        script -qec "timeout 5 '$ROOT/context_aggregator'" "$OUT/agg_e31_ok.txt" >/dev/null 2>&1 &
        agg_job=$!
        sleep 2
        sock_mode="$(stat -c '%A %U' /tmp/aggregator_sock.sock 2>/dev/null || echo 없음)"
        shm_mode="$(stat -c '%A %U' /dev/shm/caafs_context 2>/dev/null || echo 없음)"
        wait "$agg_job" 2>/dev/null
        if [ "${sock_mode%% *}" = "srwx------" ]; then pass "정상 기동 소켓 $sock_mode"
        else fail "소켓 권한이 srwx------ 가 아님: $sock_mode" "context_aggregator.c bind 전 umask"; fi
        if [ "${shm_mode%% *}" = "-rw-------" ]; then pass "정상 기동 공유 메모리 $shm_mode"
        else fail "공유 메모리 권한이 -rw------- 가 아님: $shm_mode" ""; fi
        python3 "$FAKE" --unlink >/dev/null 2>&1
        rm -f /tmp/aggregator_sock.sock 2>/dev/null
        note "감지기 값이 들어오는지(§5-1 마지막 줄)는 ./test.sh run 으로 눈 확인"
    fi
fi

# ---------------------------------------------------------------------------
# 7. #15 — 수집기 없이 감지기만 뜨면 조용히 죽는가
# ---------------------------------------------------------------------------
if want 7; then
    section "7. #15 수집기 없이 감지기"
    if pgrep -x context_aggregator >/dev/null 2>&1; then
        skip "수집기가 떠 있다"
    else
        # 수집기가 없는데 소켓 파일만 남아 있으면 ECONNREFUSED 로 갈린다 — 지우고 ENOENT 조건으로 본다
        [ -S /tmp/aggregator_sock.sock ] && rm -f /tmp/aggregator_sock.sock
        for det in process_detector dev_detector gateway_detector; do
            bin="$ROOT/detector/$det"
            if [ ! -x "$bin" ]; then skip "$det 바이너리 없음 (make -C detector)"; continue; fi
            if [ "$det" = "gateway_detector" ]; then     # curses 를 쓰므로 가짜 터미널
                script -qec "timeout 6 '$bin'" "$OUT/det_$det.txt" >/dev/null 2>&1; rc=$?
            else
                timeout 6 "$bin" >"$OUT/det_$det.txt" 2>&1; rc=$?
            fi
            if grep -qiE 'sendto|aggregator|no such file|send failed|socket' "$OUT/det_$det.txt"; then
                pass "$det → 오류를 찍는다 ($([ $rc -eq 124 ] && echo '계속 돈다' || echo "종료 $rc"))"
            elif [ -s "$OUT/det_$det.txt" ]; then
                info "$det → 출력은 있으나 전송 오류 문구가 안 보임 — $OUT/det_$det.txt 확인"
            else
                fail "$det → 아무것도 안 찍는다 (조용히 실패)" "$OUT/det_$det.txt"
            fi
            show_tail "$OUT/det_$det.txt" 2
        done
        note "wifi_detector(sudo·동글)·bt_detector_dbus(어댑터)는 하드웨어가 필요해 뺐다"
    fi
fi

# ---------------------------------------------------------------------------
# 8. N29 — gnome-mahjongg 가 프로세스 감지에 안 잡히는 원인
# ---------------------------------------------------------------------------
if want 8; then
    section "8. N29 gnome-mahjongg 프로세스 감지"
    if [ -z "${DISPLAY:-}" ]; then
        skip "DISPLAY 없음 (데스크톱 터미널에서 돌릴 것)"
    elif ! command -v gnome-mahjongg >/dev/null 2>&1; then
        skip "gnome-mahjongg 미설치"
    else
        max="$(grep -oP '#define MAX_PROCESS_CONTEXT\s+\K[0-9]+' include/caafs_struct.h)"
        started=0
        pid="$(pgrep -n -x gnome-mahjongg)"
        if [ -z "$pid" ]; then
            gnome-mahjongg >/dev/null 2>&1 &
            started=1; sleep 4
            pid="$(pgrep -n -x gnome-mahjongg)"
        fi
        if [ -z "$pid" ]; then
            fail "gnome-mahjongg 프로세스를 못 찾았다" "직접 띄워 보고 pgrep -a mahjongg"
        else
            exe="$(readlink "/proc/$pid/exe" 2>/dev/null)"
            info "pid=$pid exe=$exe  → 정책의 process 경로가 이것과 같아야 한다 (가설 ②)"
            # process_detector 와 같은 순서(/proc readdir 순)로, exe 를 읽을 수 있는 것만 센다
            total=0; rank=0
            for d in $(ls -U /proc); do
                case "$d" in *[!0-9]*) continue ;; esac
                readlink "/proc/$d/exe" >/dev/null 2>&1 || continue
                total=$((total+1))
                [ "$d" = "$pid" ] && rank=$total
            done
            info "exe 를 읽을 수 있는 프로세스 ${total}개, mahjongg 는 ${rank}번째, 상한 ${max}"
            if [ "$rank" -gt "$max" ]; then
                info "→ 가설 ① 확정: 상한 ${max}개에서 잘린다 (process_detector.c collect_all_processes)"
            else
                info "→ 상한 안쪽이다. 가설 ①은 아님 — exe 경로(가설 ②)나 GET /api/context 를 볼 것"
            fi
        fi
        [ "$started" -eq 1 ] && [ -n "$pid" ] && kill "$pid" 2>/dev/null
    fi
fi

# ---------------------------------------------------------------------------
# 요약
# ---------------------------------------------------------------------------
printf '\n==================== 요약 ====================\n'
printf '%s\n' "${SUMMARY[@]}"
printf '\nPASS %d / FAIL %d / SKIP %d   (로그 %s)\n' "$N_PASS" "$N_FAIL" "$N_SKIP" "$OUT/temp_check.log"
cat <<'EOF'

이 스크립트가 안 보는 것 (사람·하드웨어·장시간·코드 필요)
  - N17·N33·N7  실제 방에서 room: 안/밖, 한울504 측정, 걸어서 경계 진동   → QA/수동_체크리스트.md §5-3
  - N44         LO 리스너 재기동 손 관찰                                    → §7-6
  - N13·#32     CONTEXT_TIMEOUT 팝업이 따로 뜨는지 눈 확인, hold_sema 손 확인(09 가 자동으로 봄)
  - N5          §5-1 의 TUI 화면 항목, 정상 기동 뒤 감지기 값 유입         → ./test.sh run
  - N15         bt_detector 6시간 재측정                                    → 스택 띄우고 bash mem/mem.sh s3
  - N14·#33     코드(케이스·구현)가 먼저 필요
EOF

[ "$N_FAIL" -eq 0 ]
