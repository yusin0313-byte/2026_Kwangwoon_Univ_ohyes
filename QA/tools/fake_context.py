#!/usr/bin/env python3
"""
문맥 주입기 — 하드웨어 없이 공유 메모리에 가짜 문맥을 써넣는다.

CAAFS의 소비자(caafs_daemon / api_server.py / external_app.py)는 감지기를 전혀 모른다.
공유 메모리 `/caafs_context` 만 읽는다. 따라서 이 스크립트 하나가 감지기 5종을 대체한다.

    감지기 5종  ──X──┐
                      ├─→ [/caafs_context] ─→ caafs_daemon / api_server / external_app
    fake_context.py ─┘

사용 예
    # 주변 WiFi 하나만 있는 상황
    python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF

    # USB 가 꽂혀 있고 VPN 이 켜진 상황
    python3 QA/tools/fake_context.py \
        --device block:SanDisk_Ultra:SN0001:sdb1 --vpn on

    # 문맥 이탈 (전부 비움)
    python3 QA/tools/fake_context.py --clear

    # 현재 공유 메모리 내용 확인
    python3 QA/tools/fake_context.py --show

주의
    * `context_aggregator` 가 떠 있으면 실행을 거부한다. 둘 다 공유 메모리에
      쓰기 때문에 서로 덮어쓴다. (`--force` 로 무시 가능하지만 권장하지 않음)
    * 매 실행은 **전체 문맥을 새로 설정**한다. 지정하지 않은 축은 비워진다.
      즉 `--wifi A` 다음에 `--bt B` 를 실행하면 WiFi 는 사라진다.
      두 축을 동시에 두려면 한 번에 지정한다.
    * 종료해도 공유 메모리를 지우지 않는다. 데몬이 붙어 있는 동안 유지되어야 한다.
      정리는 `--unlink`.
"""

import argparse
import ctypes
import mmap
import os
import subprocess
import sys
import time

# ---------------------------------------------------------------------------
# Context 구조체는 여기서 다시 정의하지 않는다.
#
# `include/caafs_struct.h` 를 미러링한 정의가 `src/backend/api_server.py` 에 이미
# 있으므로 그것을 그대로 가져다 쓴다. 구조체를 복제하면
# `policy-manager/Policy_CLI/cli_configurator.py` 처럼 필드가 어긋나
# 값이 통째로 밀리는 사고가 재발한다 (Doc/claude/REMAINING_WORK.md D-2).
# ---------------------------------------------------------------------------
REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO_ROOT, "src", "backend"))

try:
    import posix_ipc
except ImportError:
    sys.exit(
        "posix_ipc 가 없습니다. 먼저 설치하세요:\n"
        "    python3 -m pip install -r requirements.txt"
    )

try:
    from api_server import (
        Context,
        SHM_NAME,
        SEM_NAME,
        WIFI_CONTEXT_NEEDED,
        MAX_BT_DEVICE,
        MAX_CONNECTED_BT,
        DEVICE_MAX,
        MAX_PROCESS_CONTEXT,
    )
except ImportError as error:
    sys.exit(
        f"api_server.py 를 불러오지 못했습니다: {error}\n"
        "    python3 -m pip install -r requirements.txt 를 먼저 실행하세요."
    )


# 감지기가 실제로 채워 넣는 신호 세기의 대표값.
#
# 0 을 쓰면 안 된다 — policy_eval.c 의 wifi_matches()/bt_matches() 가
# `signal == 0` / `rssi == 0` 을 "목록 끝"으로 보고 순회를 중단하기 때문에
# 0 으로 채운 항목은 조건 검사에서 아예 보이지 않는다.
DEFAULT_WIFI_SIGNAL = -40
DEFAULT_BT_RSSI = -35

AGGREGATOR_PROCESS_NAME = "context_aggregator"


# ===========================================================================
# 유틸리티
# ===========================================================================
def to_bytes(value, field_size):
    """문자열을 c_char 배열에 넣을 수 있는 bytes 로 바꾼다(NUL 자리 확보)."""
    encoded = (value or "").encode("utf-8")
    return encoded[: field_size - 1]


def split_csv(raw_value):
    """쉼표로 구분된 인자를 리스트로. 빈 값은 버린다."""
    if not raw_value:
        return []
    return [item.strip() for item in raw_value.split(",") if item.strip()]


def split_wifi_entries(raw_value, default_signal):
    """--wifi 값을 [(BSSID, 세기)] 로. 항목마다 `BSSID=dBm` 으로 세기를 따로 줄 수 있다.

    방 조건(room:)은 AP 별 세기로 판정하므로 AP 마다 다른 세기가 필요하다.
    `=` 가 없으면 --wifi-signal 값을 쓴다(예전 호출과 같다).
    세기가 정수가 아니거나 0 이면 ValueError — 0 은 '목록 끝' 표시라 쓸 수 없다.
    """
    entries = []
    for item in split_csv(raw_value):
        bssid, sep, signal_text = item.partition("=")
        bssid = bssid.strip()
        if not sep:
            entries.append((bssid, default_signal))
            continue
        try:
            signal = int(signal_text.strip())
        except ValueError:
            raise ValueError(f"세기가 정수가 아닙니다: {item}")
        if signal == 0:
            raise ValueError(f"세기에 0 을 쓸 수 없습니다: {item}")
        entries.append((bssid, signal))
    return entries


def is_aggregator_running():
    """context_aggregator 가 떠 있는지 확인한다. 판단 불가면 False."""
    try:
        result = subprocess.run(
            ["pgrep", "-x", AGGREGATOR_PROCESS_NAME],
            capture_output=True,
            text=True,
            timeout=3,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        # pgrep 이 없는 환경 — 검사를 포기하고 진행시킨다.
        return False
    return result.returncode == 0


# ===========================================================================
# 공유 메모리 열기 / 쓰기 / 읽기
# ===========================================================================
def open_shared_memory(create):
    """
    공유 메모리와 세마포어를 연다.

    aggregator(`src/context_aggregator.c:81` shm_init)와 같은 조건으로 만든다.
      - 공유 메모리: O_CREAT | O_RDWR, mode 0600, 크기 sizeof(Context)
      - 세마포어   : O_CREAT, mode 0600, 초기값 1
    """
    context_size = ctypes.sizeof(Context)

    try:
        if create:
            shm = posix_ipc.SharedMemory(
                SHM_NAME,
                flags=posix_ipc.O_CREAT,
                mode=0o600,
                size=context_size,
            )
        else:
            # 읽기 전용 경로에서는 size 를 넘기지 않는다.
            # posix_ipc 는 size 가 주어지면 ftruncate 를 시도할 수 있는데,
            # 남이 만든 세그먼트라면 권한 오류가 난다.
            shm = posix_ipc.SharedMemory(SHM_NAME, read_only=True)
    except posix_ipc.ExistentialError:
        sys.exit(
            f"공유 메모리 {SHM_NAME} 가 없습니다.\n"
            "    문맥을 먼저 설정하세요: python3 QA/tools/fake_context.py --clear"
        )
    except PermissionError:
        sys.exit(
            f"{SHM_NAME} 에 접근할 수 없습니다 (권한 없음).\n"
            "    이전에 다른 사용자(root 등)가 만들었을 수 있습니다.\n"
            f"    확인: ls -l /dev/shm{SHM_NAME}\n"
            "    정리: sudo rm /dev/shm/caafs_context /dev/shm/sem.caafs_sema"
        )

    if shm.size < context_size:
        shm.close_fd()
        sys.exit(
            f"공유 메모리 크기가 작습니다: {shm.size}B < sizeof(Context) {context_size}B\n"
            "    구조체 정의가 어긋났거나 다른 프로그램이 만든 세그먼트입니다."
        )

    try:
        semaphore = posix_ipc.Semaphore(
            SEM_NAME,
            flags=posix_ipc.O_CREAT if create else 0,
            mode=0o600,
            initial_value=1,
        )
    except posix_ipc.ExistentialError:
        shm.close_fd()
        sys.exit(f"세마포어 {SEM_NAME} 가 없습니다. --clear 로 먼저 만드세요.")

    return shm, semaphore


def with_semaphore(semaphore, action):
    """
    세마포어를 잡고 action() 을 수행한다.

    이전 실행이 비정상 종료해 세마포어가 0 에 갇혀 있으면 영원히 기다리게 되므로
    타임아웃을 둔다. 잡지 못해도 진행은 시킨다 — QA 용도에서는 멈추는 쪽이 더 나쁘다.
    """
    acquired = False
    try:
        semaphore.acquire(timeout=5)
        acquired = True
    except posix_ipc.BusyError:
        print(
            "[경고] 세마포어를 5초 안에 잡지 못했습니다. 잠금 없이 진행합니다.\n"
            "       이전 실행이 비정상 종료했을 수 있습니다 (--unlink 로 정리 가능).",
            file=sys.stderr,
        )

    try:
        return action()
    finally:
        if acquired:
            semaphore.release()


# 감지기별 갱신시각을 가진 축 7개. Context 의 *_updated_at 필드명과 같다.
AXIS_NAMES = (
    "wifi", "connected_wifi", "bt", "connected_bt",
    "gateway", "device", "process",
)

# 축별 신선도 임계. **policy_eval.c:381-385 와 같은 값이어야 한다** —
# 한쪽만 바꾸면 --show 가 "신선" 이라고 한 문맥을 데몬이 막는다.
# network 축은 정책 토큰별로 갈라지므로(gw:/subnet:/vpn: → gateway,
# connected_wifi: → connected_wifi, connected_bt: → connected_bt)
# 여기서는 필드가 아니라 **갱신시각 축** 기준으로 적는다.
AXIS_TIMEOUT_SEC = {
    "wifi": 90,
    "connected_wifi": 90,
    "bt": 30,
    "connected_bt": 30,
    "gateway": 90,
    "device": 30,
    "process": 5,
}

# --stale 로 지정한 축을 얼마나 과거로 미는가.
# 축별 임계가 process 5초 ~ wifi 90초로 제각각이라(policy_eval.c:381-385)
# 가장 긴 것보다 넉넉히 잡아 어느 축이든 확실히 낡게 만든다.
STALE_AGE_SEC = 600


def parse_stale_axes(spec):
    """--stale 값을 축 이름 집합으로 바꾼다. 'all' 이면 전부."""
    if not spec:
        return set()

    if spec.strip() == "all":
        return set(AXIS_NAMES)

    axes = set()
    for name in split_csv(spec):
        key = name.replace("-", "_")
        if key not in AXIS_NAMES:
            sys.exit(
                f"--stale 에 모르는 축이 있습니다: {name}"
                f" (쓸 수 있는 값: {', '.join(AXIS_NAMES)}, all)"
            )
        axes.add(key)
    return axes


def axis_updated_at(stale_axes, axis, now):
    """축의 갱신시각을 정한다.

    기본은 now — **감지기가 살아서 방금 보고했다**는 뜻이다. 값이 비어 있어도
    마찬가지다. 주변에 AP 가 하나도 안 잡히는 곳에서도 감지기는 "0개"를 계속
    보고하므로, **값이 없는 것과 감지기가 없는 것은 다른 상태다.**

    --stale 로 지정한 축만 과거로 민다 — 감지기가 멎은 상태다.
    """
    return now - STALE_AGE_SEC if axis in stale_axes else now


def build_context(args):
    """명령행 인자로부터 Context 를 통째로 새로 만든다.

    값(무엇이 잡혔나)과 신선도(감지기가 살아 있나)는 **서로 독립**이다.
    감지기가 실제로 만들 수 있는 네 가지 상태를 전부 표현할 수 있어야 한다 —

        값 있음 + 신선   --wifi AA:BB:...               그 AP 가 잡히는 곳에 있다
        값 다름 + 신선   --wifi FF:FF:...               다른 곳으로 옮겼다 (= 이탈)
        값 없음 + 신선   (--wifi 생략)                  AP 가 안 잡히는 곳에 있다
        값 있음 + 낡음   --wifi AA:BB:... --stale wifi  감지기가 멎어 값이 굳었다

    마지막이 공격 시나리오다(감지기를 죽여 판정을 고정). 값까지 지우면
    "조건 불일치로 통과"인지 "낡음을 못 봐서 통과"인지 구분되지 않으므로,
    값은 남기고 시각만 미는 수단이 따로 필요하다.
    """
    context = Context()
    now = int(time.time())
    stale_axes = parse_stale_axes(args.stale)

    # --- 주변 WiFi -------------------------------------------------------
    # 항목마다 BSSID=dBm 으로 세기를 줄 수 있다(방 조건용). 형식 검사는 main() 이 먼저 했다
    wifi_list = split_wifi_entries(args.wifi, args.wifi_signal)[:WIFI_CONTEXT_NEEDED]
    for index, (bssid, signal) in enumerate(wifi_list):
        context.Wifis[index].bssid = to_bytes(bssid, 18)
        context.Wifis[index].signal = signal   # 0 이면 안 됨 (위 주석 참고)
        context.Wifis[index].ssid = to_bytes(f"QA_AP_{index}", 33)
    # 값이 없어도 갱신시각은 찍는다 — AP 가 안 잡히는 곳에서도 감지기는 돈다
    context.wifi_updated_at = axis_updated_at(stale_axes, "wifi", now)

    # --- 연결된 WiFi -----------------------------------------------------
    if args.connected_wifi:
        context.connected_Wifi.bssid = to_bytes(args.connected_wifi, 18)
        context.connected_Wifi.signal = args.wifi_signal
        context.connected_Wifi.ssid = to_bytes("QA_AP_CONNECTED", 33)
    context.connected_wifi_updated_at = axis_updated_at(
        stale_axes, "connected_wifi", now)

    # --- 주변 블루투스 ---------------------------------------------------
    bt_list = split_csv(args.bt)[:MAX_BT_DEVICE]
    for index, mac in enumerate(bt_list):
        context.bt[index].mac = to_bytes(mac, 18)
        context.bt[index].name = to_bytes(f"QA_BT_{index}", 248)
        context.bt[index].rssi = args.bt_rssi            # 0 이면 안 됨
        context.bt[index].last_seen = now
    context.bt_updated_at = axis_updated_at(stale_axes, "bt", now)

    # --- 연결된 블루투스 -------------------------------------------------
    connected_bt_list = split_csv(args.connected_bt)[:MAX_CONNECTED_BT]
    for index, mac in enumerate(connected_bt_list):
        context.connected_bt[index].mac = to_bytes(mac, 18)
        context.connected_bt[index].name = to_bytes(f"QA_BT_CONN_{index}", 248)
        context.connected_bt[index].rssi = args.bt_rssi
        context.connected_bt[index].last_seen = now
    context.connected_bt_updated_at = axis_updated_at(
        stale_axes, "connected_bt", now)

    # --- 게이트웨이 / VPN ------------------------------------------------
    if args.gw_mac:
        context.GW.gw_mac = to_bytes(args.gw_mac, 24)
    if args.subnet:
        context.GW.subnet = to_bytes(args.subnet, 64)
    context.GW.tun0 = 1 if args.vpn == "on" else 0
    context.gateway_updated_at = axis_updated_at(stale_axes, "gateway", now)

    # --- 연결 장치 -------------------------------------------------------
    # 인자 형식은 정책 문자열과 같은 순서다:
    #   정책  device:<subsystem>:<model>:<serial>:<name>
    #   인자         <subsystem>:<model>:<serial>:<name>
    device_list = split_csv(args.device)[:DEVICE_MAX]
    for index, spec in enumerate(device_list):
        parts = spec.split(":")
        if len(parts) != 4:
            sys.exit(
                f"--device 형식이 잘못됐습니다: {spec}\n"
                "    형식: <subsystem>:<model>:<serial>:<name>\n"
                "    예  : block:SanDisk_Ultra:SN0001:sdb1"
            )
        subsystem, model, serial, name = parts
        context.Devices.list[index].subsystem = to_bytes(subsystem, 16)
        context.Devices.list[index].model = to_bytes(model, 64)
        context.Devices.list[index].serial = to_bytes(serial, 64)
        context.Devices.list[index].name = to_bytes(name, 64)
        context.Devices.list[index].connected_at = now
    context.Devices.count = len(device_list)
    context.device_updated_at = axis_updated_at(stale_axes, "device", now)

    # --- 실행 중 프로세스 ------------------------------------------------
    process_list = split_csv(args.process)[:MAX_PROCESS_CONTEXT]
    for index, path in enumerate(process_list):
        context.process.list[index].pid = 10000 + index      # QA 용 가짜 PID
        context.process.list[index].name = to_bytes(os.path.basename(path), 128)
        context.process.list[index].path = to_bytes(path, 256)
    context.process.count = len(process_list)
    context.process_updated_at = axis_updated_at(stale_axes, "process", now)

    return context


def write_context(context):
    """만든 Context 를 공유 메모리에 통째로 덮어쓴다."""
    shm, semaphore = open_shared_memory(create=True)
    mapped = mmap.mmap(shm.fd, shm.size)
    shm.close_fd()

    def do_write():
        mapped[: ctypes.sizeof(Context)] = bytes(context)

    try:
        with_semaphore(semaphore, do_write)
    finally:
        mapped.close()
        semaphore.close()


def read_context():
    """공유 메모리를 읽어 Context 사본을 돌려준다."""
    shm, semaphore = open_shared_memory(create=False)
    mapped = mmap.mmap(shm.fd, shm.size, prot=mmap.PROT_READ)
    shm_size = shm.size
    shm.close_fd()

    def do_read():
        return Context.from_buffer_copy(mapped)

    try:
        return with_semaphore(semaphore, do_read), shm_size
    finally:
        mapped.close()
        semaphore.close()


# ===========================================================================
# 동작별 처리
# ===========================================================================
def decode(raw_bytes):
    return raw_bytes.decode("utf-8", errors="replace")


def action_show():
    """현재 공유 메모리 내용을 사람이 읽을 수 있게 출력한다."""
    context, shm_size = read_context()
    struct_size = ctypes.sizeof(Context)

    print("=" * 60)
    print(f" 공유 메모리 {SHM_NAME}")
    print("=" * 60)

    # 매트릭스 A1 — 구조체 미러가 어긋나면 여기서 드러난다.
    match_mark = "OK" if shm_size == struct_size else "불일치"
    print(f" 세그먼트 크기   {shm_size} B")
    print(f" sizeof(Context) {struct_size} B   [{match_mark}]")
    if shm_size != struct_size:
        print("   ! include/caafs_struct.h 와 api_server.py 의 정의가 어긋났을 수 있습니다.")
    print("-" * 60)

    wifi_entries = [
        decode(context.Wifis[i].bssid)
        for i in range(WIFI_CONTEXT_NEEDED)
        if context.Wifis[i].signal != 0
    ]
    print(f" 주변 WiFi       {wifi_entries or '(없음)'}")

    connected_wifi = decode(context.connected_Wifi.bssid)
    print(f" 연결 WiFi       {connected_wifi or '(없음)'}")

    bt_entries = [
        decode(context.bt[i].mac)
        for i in range(MAX_BT_DEVICE)
        if context.bt[i].rssi != 0
    ]
    print(f" 주변 BT         {bt_entries or '(없음)'}")

    connected_bt_entries = [
        decode(context.connected_bt[i].mac)
        for i in range(MAX_CONNECTED_BT)
        if context.connected_bt[i].rssi != 0
    ]
    print(f" 연결 BT         {connected_bt_entries or '(없음)'}")

    print(f" 게이트웨이 MAC  {decode(context.GW.gw_mac) or '(없음)'}")
    print(f" 서브넷          {decode(context.GW.subnet) or '(없음)'}")
    print(f" VPN(tun0)       {'on' if context.GW.tun0 else 'off'}")

    device_count = min(context.Devices.count, DEVICE_MAX)
    print(f" 장치 {device_count}개")
    for index in range(device_count):
        device = context.Devices.list[index]
        # 정책에 그대로 붙여 넣을 수 있는 형태로 출력한다.
        print(
            "   device:{sub}:{model}:{serial}:{name}".format(
                sub=decode(device.subsystem),
                model=decode(device.model),
                serial=decode(device.serial),
                name=decode(device.name),
            )
        )

    process_count = min(context.process.count, MAX_PROCESS_CONTEXT)
    print(f" 프로세스 {process_count}개")
    for index in range(process_count):
        print(f"   {decode(context.process.list[index].path)}")

    print_freshness(context)

    print("=" * 60)


def print_freshness(context):
    """축별 갱신시각과 낡음 여부를 출력한다.

    값만 보고는 판정 결과를 예측할 수 없기 때문이다. 판정기는 조건을 비교하기
    **전에** 그 줄이 참조하는 축의 갱신시각부터 보고, 임계를 넘겼으면 조건과
    무관하게 차단한다(policy_eval.c:538). 그래서 "값은 맞는데 왜 막히지" 의
    답이 여기 있다.

    조건이 X 뿐인 정책은 어느 축도 참조하지 않으므로 이 표가 전부 [낡음]
    이어도 영향을 받지 않는다 — 낡음이 곧 차단은 아니다.
    """
    now = int(time.time())

    print("-" * 60)
    print(" 신선도 — 판정기가 조건보다 먼저 보는 것")

    for axis in AXIS_NAMES:
        updated_at = int(getattr(context, f"{axis}_updated_at"))
        timeout = AXIS_TIMEOUT_SEC[axis]

        if updated_at <= 0:
            # 감지기가 한 번도 안 뜬 상태. 판정기는 이것도 낡음으로 친다.
            print(f"   {axis:<16} 기록 없음        / 임계 {timeout:>2}초   [낡음]")
            continue

        age = now - updated_at

        if age < 0:
            # 미래 시각도 낡음이다(timestamp_expired 의 updated_at > now).
            print(f"   {axis:<16} 미래({-age}초 뒤)  / 임계 {timeout:>2}초   [낡음]")
            continue

        mark = "   [낡음]" if age > timeout else ""
        print(f"   {axis:<16} {age:>5}초 전       / 임계 {timeout:>2}초{mark}")


def action_unlink():
    """공유 메모리와 세마포어를 제거한다."""
    removed = []
    for name, remover in (
        (SHM_NAME, lambda: posix_ipc.unlink_shared_memory(SHM_NAME)),
        (SEM_NAME, lambda: posix_ipc.unlink_semaphore(SEM_NAME)),
    ):
        try:
            remover()
            removed.append(name)
        except posix_ipc.ExistentialError:
            pass
        except PermissionError:
            print(f"[경고] {name} 제거 권한이 없습니다 (다른 사용자 소유).", file=sys.stderr)

    print(f"제거됨: {', '.join(removed) if removed else '(없음)'}")


# ===========================================================================
# 진입점
# ===========================================================================
def build_parser():
    parser = argparse.ArgumentParser(
        prog="fake_context.py",
        description="하드웨어 없이 공유 메모리에 가짜 문맥을 써넣는다.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "예시\n"
            "  --wifi AA:BB:CC:DD:EE:FF\n"
            "  --device block:SanDisk_Ultra:SN0001:sdb1 --vpn on\n"
            "  --process /usr/bin/firefox\n"
            "  --clear      전부 비움 — 감지기는 살아 있다 (문맥 이탈)\n"
            "  --wifi AA:BB:CC:DD:EE:FF --stale wifi   값은 남기고 감지기만 멎음\n"
            "  --clear --stale all                     감지기가 전부 멎음\n"
            "  --show       현재 내용 확인\n"
            "  --unlink     공유 메모리 제거\n"
        ),
    )

    mode = parser.add_argument_group("동작")
    mode.add_argument("--show", action="store_true", help="현재 공유 메모리 내용 출력")
    mode.add_argument("--clear", action="store_true", help="문맥을 전부 비움")
    mode.add_argument("--unlink", action="store_true", help="공유 메모리·세마포어 제거")

    axes = parser.add_argument_group("문맥 축 (지정하지 않은 축은 비워진다)")
    axes.add_argument(
        "--wifi",
        help=(
            f"주변 WiFi BSSID, 쉼표 구분 (최대 {WIFI_CONTEXT_NEEDED}). "
            "AP 별 세기는 BSSID=dBm (예: 00:11:22:33:44:01=-50,00:11:22:33:44:02=-60)"
        ),
    )
    axes.add_argument("--connected-wifi", help="연결된 WiFi BSSID")
    axes.add_argument("--bt", help=f"주변 BT MAC, 쉼표 구분 (최대 {MAX_BT_DEVICE})")
    axes.add_argument("--connected-bt", help=f"연결된 BT MAC, 쉼표 구분 (최대 {MAX_CONNECTED_BT})")
    axes.add_argument("--process", help="실행 중 프로세스 경로, 쉼표 구분")
    axes.add_argument("--gw-mac", help="게이트웨이 MAC (정책의 gw: 조건)")
    axes.add_argument("--subnet", help="서브넷 CIDR (정책의 subnet: 조건)")
    axes.add_argument("--vpn", choices=("on", "off"), default="off", help="tun0 상태 (기본 off)")
    axes.add_argument(
        "--device",
        help="장치, 쉼표 구분. 형식 <subsystem>:<model>:<serial>:<name>",
    )

    freshness = parser.add_argument_group(
        "신선도 (감지기가 살아 있는가 — 값과는 별개다)")
    freshness.add_argument(
        "--stale",
        metavar="축",
        help=(
            "감지기가 멎은 축을 쉼표로. all 이면 전부. "
            "값은 그대로 두고 갱신시각만 과거로 민다. "
            f"쓸 수 있는 값: {', '.join(AXIS_NAMES)}, all"
        ),
    )

    tuning = parser.add_argument_group("세부 조정")
    tuning.add_argument(
        "--wifi-signal",
        type=int,
        default=DEFAULT_WIFI_SIGNAL,
        help=f"WiFi 신호 세기 (기본 {DEFAULT_WIFI_SIGNAL}). 0 은 '목록 끝'으로 해석되므로 금지",
    )
    tuning.add_argument(
        "--bt-rssi",
        type=int,
        default=DEFAULT_BT_RSSI,
        help=f"BT RSSI (기본 {DEFAULT_BT_RSSI}). 0 금지",
    )
    tuning.add_argument(
        "--force",
        action="store_true",
        help="context_aggregator 가 떠 있어도 강행 (권장하지 않음)",
    )

    return parser


def main():
    parser = build_parser()
    args = parser.parse_args()

    if args.unlink:
        action_unlink()
        return 0

    if args.show:
        action_show()
        return 0

    # aggregator 도 공유 메모리에 쓰기 때문에 동시에 돌면 서로 덮어쓴다.
    if is_aggregator_running() and not args.force:
        print(
            f"[중단] {AGGREGATOR_PROCESS_NAME} 가 실행 중입니다.\n"
            "       둘 다 공유 메모리에 쓰기 때문에 문맥이 계속 덮어써집니다.\n"
            "       aggregator 를 먼저 종료하세요. (강행하려면 --force)",
            file=sys.stderr,
        )
        return 2

    if args.wifi_signal == 0 or args.bt_rssi == 0:
        print(
            "[중단] 신호 세기에 0 을 쓸 수 없습니다.\n"
            "       policy_eval.c 가 0 을 '목록 끝'으로 보고 순회를 멈추기 때문에\n"
            "       0 으로 채운 항목은 조건 검사에서 보이지 않습니다.",
            file=sys.stderr,
        )
        return 2

    # --wifi 의 AP 별 세기(BSSID=dBm) 형식 검사 — 공유 메모리에 쓰기 전에 막는다
    try:
        split_wifi_entries(args.wifi, args.wifi_signal)
    except ValueError as error:
        print(f"[중단] --wifi: {error}", file=sys.stderr)
        return 2

    if args.clear:
        # 인자를 전부 비운 상태로 새 Context 를 만들면 그것이 곧 '문맥 이탈'이다.
        # 값만 비울 뿐 감지기는 살아 있는 것으로 둔다 — 강의실을 나가도 감지기는
        # 계속 돌면서 "AP 0개"를 보고하기 때문이다. 감지기까지 멎은 상태를
        # 만들려면 --clear --stale all 로 명시한다.
        stale_spec = args.stale
        args = parser.parse_args([])
        args.stale = stale_spec

    write_context(build_context(args))

    axes_set = []
    if args.wifi:
        axes_set.append(f"wifi={args.wifi}")
    if args.connected_wifi:
        axes_set.append(f"connected_wifi={args.connected_wifi}")
    if args.bt:
        axes_set.append(f"bt={args.bt}")
    if args.connected_bt:
        axes_set.append(f"connected_bt={args.connected_bt}")
    if args.process:
        axes_set.append(f"process={args.process}")
    if args.gw_mac:
        axes_set.append(f"gw={args.gw_mac}")
    if args.subnet:
        axes_set.append(f"subnet={args.subnet}")
    if args.vpn == "on":
        axes_set.append("vpn=on")
    if args.device:
        axes_set.append(f"device={args.device}")

    print(f"문맥 설정 완료: {', '.join(axes_set) if axes_set else '(전부 비움)'}")

    # 낡게 만든 축은 따로 알린다. 조용히 넘어가면 "왜 다 막히지" 를 뒤지게 된다.
    stale_axes = parse_stale_axes(args.stale)
    if stale_axes:
        print(f"  낡음(감지기 멎음): {', '.join(sorted(stale_axes))}"
              f" — {STALE_AGE_SEC}초 전으로 설정")
    return 0


if __name__ == "__main__":
    sys.exit(main())
