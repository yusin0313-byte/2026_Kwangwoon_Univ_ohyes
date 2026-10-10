#!/usr/bin/env python3
"""열어 둔 fd 가 판정이 바뀐 뒤에도 계속 읽히는지 본다 (매트릭스 E26·E28).

    stale_read_probe.py <마운트_파일경로> <fake_context.py 경로> <주입할 BSSID>
    stale_read_probe.py --policy <마운트_파일경로> <fake_context.py 경로> <주입할 BSSID> \\
                        <백킹_파일경로> <걸 정책 문자열>

두 모드 모두 먼저 파일을 열고 한 번 읽어 "지금은 읽힌다"를 확인한 뒤, 같은 fd 로
계속 읽는다.

- 기본(stale) 모드 — 값은 그대로 두고 갱신시각만 민다(= 감지기가 멎은 상태). E26
- --policy 모드   — 문맥은 그대로 두고 **백킹 파일에 정책만 건다**(= 웹 UI 가 정책을
                    저장한 상태). 웹 UI(api_server.py)와 똑같이 정책 세대 토큰
                    (CAAFS_POLICY_GENERATION_FILE)을 UPDATING → COMMITTED 로 올린다.
                    데몬은 이 토큰이 바뀌어야 정책 파싱 캐시를 버린다 — 토큰 없이
                    xattr 만 쓰면 반영되지 않는다. E28

종료 코드
    0  BLOCKED         바뀐 뒤 차단됐다 (정상)
    1  STILL_READABLE  계속 읽혔다 (회귀)
    2  PREMISE_FAILED  바꾸기 전부터 안 읽혔다 (전제 위반 — 조건 판정 쪽 문제)

**매 읽기 전에 페이지 캐시를 버린다.** 안 버리면 커널이 캐시된 페이지로 바로
답해 `caf_read` 가 호출조차 되지 않아, 판정이 바뀌어도 계속 읽힌다. 그것은 이 검사의
실패가 아니라 별개 한계다 — 매트릭스 `E27`, `기타/할일_원본/고칠것_우선순위.md` P0-38.
"""
import os
import subprocess
import sys
import time

# 웹 UI 와 같은 토큰 발행 함수를 쓰려고 저장소 루트를 import 경로에 넣는다
# (QA/tools/ → 저장소 루트). 파일 위치는 CAAFS_POLICY_GENERATION_FILE 환경변수로 받는다.
sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))
from src.policy_generation import (  # noqa: E402
    begin_policy_cache_update,
    finish_policy_cache_update,
)

# ctx_watch 폴링이 0.2초다. 넉넉히 4초까지 기다린다.
POLL_INTERVAL_SEC = 0.2
MAX_WAIT_STEPS = 20

# --policy 모드는 2초까지만 기다린다. 토큰이 바뀌면 다음 read 에서 바로 반영되므로
# 2초면 충분하다. 길게 기다리면 문맥 쪽 변화(5초 뒤 process 축 낡음 등)로 막혀
# "정책 변경이 반영됐다" 와 구분이 안 된다.
POLICY_MAX_WAIT_STEPS = 10

# 분 경계에서도 세대가 오른다(시간 조건용). 검사 도중 분이 바뀌면 역시 고치기 전
# 코드가 통과하므로, 매분 57초 이후에는 다음 분이 될 때까지 기다렸다 시작한다.
MINUTE_GUARD_SEC = 57


def open_reader(view_path):
    """fd 를 열고, 페이지 캐시를 버린 뒤 읽는 함수를 돌려준다."""
    fd = os.open(view_path, os.O_RDONLY)

    def read_once():
        os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
        return os.pread(fd, 32, 0)

    return read_once


def wait_until_blocked(read_once, steps):
    """steps × 0.2초 동안 읽어 보고 막히면 0, 끝까지 읽히면 1."""
    started = time.monotonic()
    for _ in range(steps):
        time.sleep(POLL_INTERVAL_SEC)
        try:
            read_once()
        except OSError as error:
            print("BLOCKED errno=%d after=%.1fs"
                  % (error.errno, time.monotonic() - started))
            return 0

    print("STILL_READABLE")
    return 1


def run_stale(view_path, fake_context, bssid):
    read_once = open_reader(view_path)

    try:
        read_once()
    except OSError as error:
        print("PREMISE_FAILED errno=%d" % error.errno)
        return 2

    # 값은 그대로 두고 갱신시각만 민다 = "감지기가 멎었다"
    subprocess.run(
        [sys.executable, fake_context, "--wifi", bssid, "--stale", "wifi"],
        check=True, capture_output=True)

    return wait_until_blocked(read_once, MAX_WAIT_STEPS)


def run_policy(view_path, fake_context, bssid, backing_path, policy):
    # 분 경계를 피한다
    while int(time.time()) % 60 >= MINUTE_GUARD_SEC:
        time.sleep(POLL_INTERVAL_SEC)

    # 문맥을 새로 찍어 process 축 낡음 전이를 5초 뒤로 민다.
    # 주입 자체도 세대를 올리므로 ctx_watch 가 한 바퀴 돌 때까지 기다린 뒤 연다.
    subprocess.run(
        [sys.executable, fake_context, "--wifi", bssid],
        check=True, capture_output=True)
    time.sleep(POLL_INTERVAL_SEC * 2)

    read_once = open_reader(view_path)

    try:
        read_once()   # 여기서 정책 파싱 캐시가 찬다(정책 없음)
    except OSError as error:
        print("PREMISE_FAILED errno=%d" % error.errno)
        return 2

    # 웹 UI 와 같은 경로 — 데몬을 거치지 않고 백킹 파일에 직접 쓰되,
    # api_server.py 처럼 앞뒤로 정책 세대 토큰을 올려 데몬에 변경을 알린다
    token = begin_policy_cache_update()
    committed = False
    try:
        os.setxattr(backing_path, "user.cafs.policy", policy.encode())
        committed = True
    finally:
        finish_policy_cache_update(token, committed=committed)

    return wait_until_blocked(read_once, POLICY_MAX_WAIT_STEPS)


def main():
    args = sys.argv[1:]

    if len(args) == 6 and args[0] == "--policy":
        return run_policy(*args[1:])

    if len(args) == 3:
        return run_stale(*args)

    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
