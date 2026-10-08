#!/usr/bin/env python3
"""세마포어 /caafs_sema 를 붙잡거나, 붙잡은 채 죽는다 — 무한 대기 재현용.

QA-LEVEL: L2 (스택이 떠 있어야 함 — 수집기·데몬·API)
QA-WHAT:  세마포어가 0 에 갇혔을 때 데몬·API 가 멈추지 않는지 (매트릭스 E30)
QA-NEEDS: python3-posix-ipc, `./test.sh webui` 또는 `./test.sh run` 으로 띄운 스택
QA-RUN:   python3 QA/tools/hold_sema.py hold 5

    hold_sema.py show        현재 값 (1 = 비어 있음, 0 = 누가 쥐고 있음)
    hold_sema.py hold <초>   잡고 N초 버틴 뒤 놓는다  → 살아 있는 프로세스가 쥔 경우
    hold_sema.py die         잡은 채 그대로 죽는다      → 쥔 채 죽은 경우(값 0 이 남는다)

`die` 뒤에는 저절로 안 풀린다. `./test.sh stop` 하거나, 수집기와 데몬을 다시 띄운다
(수집기가 시작할 때 옛 세마포어를 지우고 새로 만든다).
"""

import os
import sys
import time

try:
    import posix_ipc
except ImportError:
    sys.exit("posix_ipc 가 없습니다. 먼저 설치하세요: pip install posix_ipc")

SEM_NAME = "/caafs_sema"   # include/shm_context.h 의 SEM_NAME 과 같아야 한다

# 이미 누가 쥐고 있으면 이 스크립트까지 멈추지 않도록 획득에 상한을 둔다
ACQUIRE_TIMEOUT_SEC = 2


def open_sema():
    try:
        return posix_ipc.Semaphore(SEM_NAME)
    except posix_ipc.ExistentialError:
        sys.exit(f"세마포어 {SEM_NAME} 가 없습니다. 수집기(또는 fake_context.py)를 먼저 띄우세요.")


def acquire(sema):
    try:
        sema.acquire(timeout=ACQUIRE_TIMEOUT_SEC)
    except posix_ipc.BusyError:
        sys.exit(f"{ACQUIRE_TIMEOUT_SEC}초 안에 못 잡았습니다 — 이미 누가 쥐고 있습니다(값 {sema.value}).")


def main(argv):
    if len(argv) < 2 or argv[1] not in ("show", "hold", "die"):
        sys.exit(__doc__)

    sema = open_sema()
    command = argv[1]

    if command == "show":
        print(f"{SEM_NAME} value={sema.value}")
        return

    if command == "hold":
        seconds = float(argv[2]) if len(argv) > 2 else 5.0
        acquire(sema)
        print(f"잡았다 — {seconds:g}초 버틴다 (그동안 데몬 판정·/api/context 가 대기 시간 초과여야 한다)")
        try:
            time.sleep(seconds)
        finally:
            # Ctrl+C 로 끊어도 놓고 나간다
            sema.release()
        print("놓았다")
        return

    # die: release 없이 즉시 종료한다. atexit·finally 도 안 돈다
    acquire(sema)
    print(f"잡은 채 죽는다 — {SEM_NAME} 가 값 0 으로 남는다")
    sys.stdout.flush()
    os._exit(0)


if __name__ == "__main__":
    main(sys.argv)
