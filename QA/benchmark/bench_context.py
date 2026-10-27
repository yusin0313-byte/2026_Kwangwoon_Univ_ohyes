#!/usr/bin/env python3
"""벤치마크용 문맥을 공유 메모리에 쓴다. 갱신시각을 주기적으로 새로 찍는 갱신기로도 쓴다.

QA-LEVEL: L2
QA-WHAT:  현실적인 크기의 문맥(주변 WiFi 16, BT 20, 프로세스 150, 장치 3, 게이트웨이)을 기록
QA-NEEDS: python3, posix_ipc. context_aggregator 가 떠 있으면 안 된다(writer 충돌)
QA-RUN:   bench_lib.sh 가 부른다. 손으로는 python3 QA/benchmark/bench_context.py --once

왜 현실적인 크기인가:
  정책 조건 비교는 "조건 목록 × 문맥 목록" 을 훑는다. 빈 문맥으로 재면 비교가
  0회라 판정 비용이 실제보다 작게 나온다. 값은 실제 감지기가 채우는 상한 근처로 잡았다
  (WiFi 는 WIFI_CONTEXT_NEEDED 16 이 상한, 프로세스는 데스크톱 세션 기준 150 정도).

왜 갱신기가 필요한가:
  데몬은 정책이 참조하는 축의 갱신시각이 임계(프로세스 5초, BT 30초, WiFi 90초)를
  넘으면 조건과 무관하게 막는다(CONTEXT_TIMEOUT). 측정이 길어지면 통과 경로 대신
  차단 경로를 재게 되므로 2초마다 같은 값을 새 시각으로 다시 쓴다.

같은 값을 C 판정 측정기(policy_eval_bench.c)도 쓴다 — 값을 바꾸면 거기도 맞춘다.
"""

import argparse
import os
import signal
import sys
import time

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "QA", "tools"))
import fake_context as fc  # noqa: E402  (경로를 넣은 뒤 import 해야 한다)

# ---- 벤치마크 문맥(값) — policy_eval_bench.c 의 fill_context() 와 같다 ----
WIFI = [f"aa:bb:cc:00:00:{i:02x}={-40 - i * 2}" for i in range(16)]
BT = [f"11:22:33:00:00:{i:02x}" for i in range(20)]
PROCESSES = [f"/usr/bin/bench_proc_{i:03d}" for i in range(150)]
DEVICES = [f"usb:BenchModel{i}:SN{i:04d}:benchdev{i}" for i in range(3)]
CONNECTED_WIFI = "aa:bb:cc:00:00:00"
CONNECTED_BT = "11:22:33:00:00:00"
GW_MAC = "00:11:22:33:44:55"
SUBNET = "192.168.10.20"


def bench_args():
    """fake_context.build_context() 가 읽는 인자를 모두 채운다(빠지면 AttributeError)."""
    return argparse.Namespace(
        wifi=",".join(WIFI), wifi_signal=fc.DEFAULT_WIFI_SIGNAL,
        connected_wifi=CONNECTED_WIFI,
        bt=",".join(BT), bt_rssi=fc.DEFAULT_BT_RSSI,
        connected_bt=CONNECTED_BT,
        gw_mac=GW_MAC, subnet=SUBNET, vpn="off",
        device=",".join(DEVICES),
        process=",".join(PROCESSES),
        stale=None,   # 모든 축 신선
    )


def write_once():
    fc.write_context(fc.build_context(bench_args()))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--once", action="store_true", help="한 번 쓰고 끝낸다")
    group.add_argument("--loop", type=float, metavar="초", help="이 간격으로 계속 다시 쓴다")
    args = parser.parse_args()

    if fc.is_aggregator_running():
        sys.exit("context_aggregator 가 실행 중이다 — 공유 메모리 writer 가 둘이 된다. 중단.")

    if args.once:
        write_once()
        return

    # 갱신기: TERM 을 받으면 조용히 끝난다.
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    while True:
        write_once()
        time.sleep(args.loop)


if __name__ == "__main__":
    main()
