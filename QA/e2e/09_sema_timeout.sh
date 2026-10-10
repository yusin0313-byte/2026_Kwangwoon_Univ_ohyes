#!/usr/bin/env bash
#
# QA-LEVEL: L2
# QA-WHAT:  세마포어가 0 에 갇혀도(쥐고 버팀 / 쥔 채 죽음) 데몬·API 가 멈추지 않는가
# QA-NEEDS: 리눅스 + fuse3 (마운트). aggregator 는 꺼야 한다. 케이스 5 는 `script`, 6 은 스택이 꺼져 있어야 함
# QA-RUN:   bash QA/e2e/09_sema_timeout.sh   (전체는 make qa-e2e)
# QA-COVERS: E30(세마포어 대기 상한)
#
# 09 — 세마포어 대기 상한 (A-4, 계획서 plans/PLAN_세마포어_타임아웃_2026-09-23.md)
#
# 세마포어를 못 얻으면 데몬은 문맥 없이 판정한다. 그러면
#   - 문맥 조건이 있는 줄  → DENY (CONTEXT_TIMEOUT)
#   - 시간·조건 없음 줄    → 평소대로
#   - 정책 없는 파일       → 평소대로
# 가 되어야 하고, 무엇보다 **cat 이 멈추지 않아야** 한다.
#
# "원래는 열려야 하는" 상태에서 막히는 걸 보려고 mismatch 정책을 쓴다 —
# 지정 BSSID 가 보이면 통과, 안 보이면 차단. 그 BSSID 를 주입해 둔 채 세마포어를 막는다.

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "09_sema_timeout" "세마포어 대기 상한" "$@"
qa_setup

HOLD_SEMA="$QA_LIB_DIR/hold_sema.py"
TARGET_BSSID="AA:BB:CC:DD:EE:FF"
HOLD_PID=""

# 한 번 cat 하는 데 허용할 시간(초). 판정 한 번에 최대 200ms 이고 cat 은 getattr·open·read 로
# 몇 번 판정하므로 1초 남짓이면 끝난다. 이걸 넘기면 "멈춤" 으로 본다.
CAT_LIMIT_SEC=5

# ---------------------------------------------------------------------------
# 정리 — 세마포어를 0 인 채로 남기면 뒤이은 e2e 의 fake_context 가 매번 5초씩 기다린다.
# 이름을 지워 두면 다음 fake_context 쓰기가 값 1 짜리로 새로 만든다.
# ---------------------------------------------------------------------------
sema_cleanup() {
    [ -n "$HOLD_PID" ] && kill "$HOLD_PID" 2>/dev/null
    python3 -c 'import posix_ipc
try:
    posix_ipc.unlink_semaphore("/caafs_sema")
except posix_ipc.ExistentialError:
    pass' 2>/dev/null
    qa_teardown
}
trap sema_cleanup EXIT INT TERM

qa_mkfile "ctx_file.txt" "ctx-content"
qa_set_policy "ctx_file.txt" \
    "r_ctx|X|X|${TARGET_BSSID}|X|X|X|X|deny|false|mode:mismatch"
qa_info "ctx_file.txt   : r_ctx|X|X|${TARGET_BSSID}|X|X|X|X|deny|false|mode:mismatch  (wifi 가 보이면 통과)"

qa_mkfile "time_file.txt" "time-content"
qa_set_policy "time_file.txt" "r_time|X|X|X|X|X|X|X|read_only"
qa_info "time_file.txt  : r_time|X|X|X|X|X|X|X|read_only  (문맥 축 없음 — 읽기는 됨)"

qa_mkfile "no_policy.txt" "plain-content"

# ---------------------------------------------------------------------------
# 도우미
# ---------------------------------------------------------------------------

# 밀리초 단위 현재 시각
now_ms() { printf '%s' "$(( $(date +%s%N) / 1000000 ))"; }

# cat 을 시간 제한을 걸어 돌린다. 결과를 전역에 남긴다.
#   CAT_STATUS  : cat 종료 코드 (124 = 시간 초과 = 멈춤)
#   CAT_OUTPUT  : 표준출력+표준에러
#   CAT_MS      : 걸린 시간
timed_cat() {
    local start end
    start="$(now_ms)"
    CAT_OUTPUT="$(timeout "$CAT_LIMIT_SEC" cat "$(qa_view_path "$1")" 2>&1)"
    CAT_STATUS=$?
    end="$(now_ms)"
    CAT_MS=$(( end - start ))
}

# 멈추지 않고 EACCES 로 막히는가
assert_denied_not_hung() {
    local path="$1" label="$2"
    timed_cat "$path"
    if [ "$CAT_STATUS" -eq 124 ]; then
        qa_fail "$label" "${CAT_LIMIT_SEC}초 안에 EACCES" "멈춤 (${CAT_LIMIT_SEC}초 초과)" \
                "src/fuse_passthrough.c shm_snapshot — sem_timedwait"
    elif [ "$CAT_STATUS" -ne 0 ] && printf '%s' "$CAT_OUTPUT" | grep -qi 'permission denied'; then
        qa_pass "$label (${CAT_MS}ms)"
    else
        qa_fail "$label" "EACCES" "종료 코드 $CAT_STATUS / $CAT_OUTPUT" \
                "src/policy_eval.c policy_context_timeout — context NULL 이면 DENY"
    fi
}

# 멈추지 않고 읽히는가
assert_readable_not_hung() {
    local path="$1" expected="$2" label="$3"
    timed_cat "$path"
    if [ "$CAT_STATUS" -eq 124 ]; then
        qa_fail "$label" "${CAT_LIMIT_SEC}초 안에 읽힘" "멈춤 (${CAT_LIMIT_SEC}초 초과)" \
                "src/fuse_passthrough.c shm_snapshot — sem_timedwait"
    elif [ "$CAT_STATUS" -eq 0 ] && [ "$CAT_OUTPUT" = "$expected" ]; then
        qa_pass "$label (${CAT_MS}ms)"
    else
        qa_fail "$label" "'$expected'" "종료 코드 $CAT_STATUS / $CAT_OUTPUT" \
                "src/fuse_passthrough.c resolve_policy"
    fi
}

# 데몬 로그에 문자열이 있는가
assert_log_has() {
    local needle="$1" label="$2"
    if grep -qF "$needle" "$QA_ARTIFACTS/fuse_log.txt" 2>/dev/null; then
        qa_pass "$label"
    else
        qa_fail "$label" "fuse_log.txt 에 '$needle'" "없음" \
                "src/fuse_passthrough.c shm_snapshot 로그"
    fi
}

sema_value() {
    python3 "$HOLD_SEMA" show 2>/dev/null | sed -n 's/.*value=\([0-9-]*\).*/\1/p'
}

# ---------------------------------------------------------------------------
if qa_should_run 1; then
qa_case "1. 기준 — 세마포어가 비어 있으면 셋 다 읽힌다"

    qa_context --wifi "$TARGET_BSSID"

    assert_readable_not_hung "ctx_file.txt"  "ctx-content"   "문맥 조건 파일 읽힘"
    assert_readable_not_hung "time_file.txt" "time-content"  "시간 전용 파일 읽힘"
    assert_readable_not_hung "no_policy.txt" "plain-content" "정책 없는 파일 읽힘"
fi

# ---------------------------------------------------------------------------
if qa_should_run 2; then
qa_case "2. 누가 쥐고 버틸 때 — 멈추지 않고, 문맥 조건 줄만 막힌다"

    qa_context --wifi "$TARGET_BSSID"

    python3 "$HOLD_SEMA" hold 6 >"$QA_ARTIFACTS/hold.log" 2>&1 &
    HOLD_PID=$!
    sleep 0.5

    if [ "$(sema_value)" != "0" ]; then
        qa_fail "세마포어가 잡혔다" "value=0" "value=$(sema_value)" "QA/tools/hold_sema.py"
    else
        assert_denied_not_hung   "ctx_file.txt"                  "문맥 조건 파일 → EACCES, 멈추지 않음"
        assert_readable_not_hung "time_file.txt" "time-content"  "시간 전용 파일은 그대로 읽힘"
        assert_readable_not_hung "no_policy.txt" "plain-content" "정책 없는 파일은 그대로 읽힘"
        assert_log_has "[SHM] semaphore wait timed out" "타임아웃 로그가 남음"
    fi

    wait "$HOLD_PID" 2>/dev/null
    HOLD_PID=""
    sleep 0.5

    assert_readable_not_hung "ctx_file.txt" "ctx-content" "놓은 뒤 다시 읽힘"
    assert_log_has "[SHM] semaphore wait recovered" "회복 로그가 남음"
fi

# ---------------------------------------------------------------------------
if qa_should_run 3; then
qa_case "3. API 서버 — 쥐고 있으면 0.2초 만에 error 를 돌려준다"

    if ! python3 -c 'import flask, flask_cors' 2>/dev/null; then
        qa_info "flask 가 없어 건너뜀"
    else
        qa_context --wifi "$TARGET_BSSID"

        python3 "$HOLD_SEMA" hold 4 >"$QA_ARTIFACTS/hold_api.log" 2>&1 &
        HOLD_PID=$!
        sleep 0.5

        # api_server 를 모듈로 올려 get_current_context() 만 부른다 (서버를 띄우지 않는다).
        # $(...) 안 heredoc 은 bash 파싱 경고가 나므로 -c 로 넘긴다.
        api_code='import importlib.util, sys, time
spec = importlib.util.spec_from_file_location("api_server", sys.argv[1])
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
start = time.monotonic()
result = mod.get_current_context()
elapsed = int((time.monotonic() - start) * 1000)
error = result.get("error", "NO_ERROR")
print(str(elapsed) + "ms " + error)'
        api_out="$(timeout "$CAT_LIMIT_SEC" python3 -c "$api_code" "$QA_ROOT/src/backend/api_server.py" 2>&1)"
        api_status=$?

        if [ "$api_status" -eq 124 ]; then
            qa_fail "API 가 멈추지 않음" "${CAT_LIMIT_SEC}초 안에 응답" "멈춤" \
                    "src/backend/api_server.py get_current_context — acquire(timeout)"
        elif printf '%s' "$api_out" | grep -q 'Semaphore is busy'; then
            qa_pass "API 가 busy error 로 응답 ($(printf '%s' "$api_out" | tail -1 | cut -d' ' -f1))"
        else
            qa_fail "API 가 busy error 로 응답" "'Semaphore is busy'" "$api_out" \
                    "src/backend/api_server.py get_current_context"
        fi

        wait "$HOLD_PID" 2>/dev/null
        HOLD_PID=""
    fi
fi

# ---------------------------------------------------------------------------
if qa_should_run 4; then
qa_case "4. 쥔 채 죽었을 때 — 값 0 이 남아도 데몬은 멈추지 않는다"

    qa_context --wifi "$TARGET_BSSID"

    python3 "$HOLD_SEMA" die >"$QA_ARTIFACTS/die.log" 2>&1
    sleep 0.3

    if [ "$(sema_value)" != "0" ]; then
        qa_fail "쥔 채 죽은 뒤 값 0" "value=0" "value=$(sema_value)" "QA/tools/hold_sema.py die"
    else
        qa_pass "쥔 채 죽은 뒤 값 0 이 남음"
        assert_denied_not_hung   "ctx_file.txt"                  "문맥 조건 파일 → EACCES, 멈추지 않음"
        assert_readable_not_hung "no_policy.txt" "plain-content" "정책 없는 파일은 그대로 읽힘"
    fi

    if kill -0 "$QA_DAEMON_PID" 2>/dev/null; then
        qa_pass "데몬이 살아 있음"
    else
        qa_fail "데몬이 살아 있음" "프로세스 존재" "죽음" "$QA_ARTIFACTS/daemon.log"
    fi
fi

# ---------------------------------------------------------------------------
if qa_should_run 5; then
qa_case "5. 수집기를 다시 띄우면 세마포어가 새로 만들어진다"

    # 케이스 4 를 건너뛰었으면(--only 5) 여기서 세마포어를 만들고 값 0 으로 만든다
    if [ "$(sema_value)" != "0" ]; then
        qa_context --wifi "$TARGET_BSSID"
        python3 "$HOLD_SEMA" die >/dev/null 2>&1
    fi

    if ! command -v script >/dev/null 2>&1; then
        qa_info "script(util-linux) 가 없어 건너뜀 — 수집기는 curses 라 터미널이 필요하다"
    elif [ ! -x "$QA_ROOT/context_aggregator" ]; then
        qa_info "context_aggregator 가 없어 건너뜀 — make"
    else
        # 가짜 터미널에서 2초만 띄웠다 내린다. 시작할 때 sem_unlink → 새로 만든다.
        # --foreground 필수 — 없으면 timeout 이 script 를 백그라운드로 돌려 터미널을 못 잡고
        # 수집기를 아예 못 띄운다(로그가 비고 세마포어가 안 바뀐다).
        ( cd "$QA_ARTIFACTS" && TERM=xterm timeout --foreground -s TERM 2 \
              script -qfc "$QA_ROOT/context_aggregator" /dev/null ) \
              >"$QA_ARTIFACTS/aggregator.log" 2>&1
        # script 가 죽어도 자식이 남을 수 있다 — 남으면 뒤이은 e2e 의 사전 점검에 걸린다
        pkill -TERM -f "$QA_ROOT/context_aggregator" 2>/dev/null
        sleep 0.3

        value="$(sema_value)"
        if [ "$value" = "1" ]; then
            qa_pass "수집기 재시작 후 세마포어 값 1"
        else
            qa_fail "수집기 재시작 후 세마포어 값 1" "value=1" "value=${value:-없음}" \
                    "src/context_aggregator.c shm_init — sem_unlink (수집기 로그 $QA_ARTIFACTS/aggregator.log)"
        fi

        # 떠 있는 데몬은 옛 세마포어(값 0)를 계속 쥐고 있다 — 데몬도 다시 띄워야 하는 이유
        assert_denied_not_hung "ctx_file.txt" "재시작 안 한 데몬은 여전히 막힘(데몬도 다시 띄워야 함)"
    fi
fi

# ---------------------------------------------------------------------------
if qa_should_run 6; then
qa_case "6. ./test.sh stop 이 /dev/shm 흔적을 지운다"

    # test.sh stop 은 이름으로 프로세스를 죽인다. 사용자 스택이 떠 있으면 건드리지 않는다.
    if pgrep -f "src/backend/api_server.py|src/external_app.py|detector/.*_detector|vite" >/dev/null 2>&1 \
       || mountpoint -q "${CAAFS_MOUNT_DIR:-/tmp/fuse_mount}" 2>/dev/null; then
        qa_info "실행 중인 스택이 있어 건너뜀 — 스택을 내린 뒤 --only 6 으로 다시"
    else
        # 흔적이 있는 상태를 보장한다
        qa_context --wifi "$TARGET_BSSID"
        ( cd "$QA_ROOT" && bash ./test.sh stop ) >"$QA_ARTIFACTS/test_sh_stop.log" 2>&1

        if [ ! -e /dev/shm/caafs_context ] && [ ! -e /dev/shm/sem.caafs_sema ]; then
            qa_pass "caafs_context·sem.caafs_sema 가 지워짐"
        else
            qa_fail "caafs_context·sem.caafs_sema 가 지워짐" "둘 다 없음" \
                    "$(ls /dev/shm | grep caafs | tr '\n' ' ')" "test.sh stop_webui 끝"
        fi
    fi
fi

qa_report
