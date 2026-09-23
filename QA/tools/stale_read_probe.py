#!/usr/bin/env python3
"""열어 둔 fd 가 문맥이 낡았을 때 막히는지 본다 (매트릭스 E26).

    stale_read_probe.py <마운트_파일경로> <fake_context.py 경로> <주입할 BSSID>

먼저 파일을 열고 한 번 읽어 "지금은 읽힌다"를 확인한 뒤, 값은 그대로 두고
갱신시각만 밀어(= 감지기가 멎은 상태) 같은 fd 로 계속 읽는다.

종료 코드
    0  BLOCKED         낡은 뒤 차단됐다 (정상)
    1  STILL_READABLE  계속 읽혔다 (회귀)
    2  PREMISE_FAILED  낡게 만들기 전부터 안 읽혔다 (전제 위반 — 조건 판정 쪽 문제)

**매 읽기 전에 페이지 캐시를 버린다.** 안 버리면 커널이 캐시된 페이지로 바로
답해 `caf_read` 가 호출조차 되지 않아, 낡아도 계속 읽힌다. 그것은 이 검사의
실패가 아니라 별개 한계다 — 매트릭스 `E27`, `기타/고칠것_우선순위.md` P0-38.
"""
import os
import subprocess
import sys
import time

# ctx_watch 폴링이 0.2초다. 넉넉히 4초까지 기다린다.
POLL_INTERVAL_SEC = 0.2
MAX_WAIT_STEPS = 20


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2

    view_path, fake_context, bssid = sys.argv[1], sys.argv[2], sys.argv[3]

    fd = os.open(view_path, os.O_RDONLY)

    def read_once():
        os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
        return os.pread(fd, 32, 0)

    try:
        read_once()
    except OSError as error:
        print("PREMISE_FAILED errno=%d" % error.errno)
        return 2

    # 값은 그대로 두고 갱신시각만 민다 = "감지기가 멎었다"
    subprocess.run(
        [sys.executable, fake_context, "--wifi", bssid, "--stale", "wifi"],
        check=True, capture_output=True)

    for _ in range(MAX_WAIT_STEPS):
        time.sleep(POLL_INTERVAL_SEC)
        try:
            read_once()
        except OSError as error:
            print("BLOCKED errno=%d" % error.errno)
            return 0

    print("STILL_READABLE")
    return 1


if __name__ == "__main__":
    sys.exit(main())
