# QA 도구

| 파일 | 역할 |
|---|---|
| `fake_context.py` | 공유 메모리에 가짜 문맥 주입 — 하드웨어 없이 문맥 조건을 만든다 |
| `qa_lib.sh` | e2e 공통 함수(마운트·assert·집계) |

> `auto_run`/`auto_close` 전용 도구는 **`QA/autorun/`** 에 따로 있다
> (`fixtures.sh`, `run.sh`). 그쪽도 `fake_context.py` 를 쓴다.

## `fake_context.py` — 문맥 주입기

하드웨어 없이 공유 메모리 `/caafs_context`에 가짜 문맥을 써넣는다.

```
감지기 5종  ──X──┐
                  ├─→ [/caafs_context] ─→ caafs_daemon / api_server / external_app
fake_context.py ─┘
```

CAAFS의 소비자들은 감지기를 전혀 모르고 **공유 메모리만 읽는다.** 그래서 이 스크립트
하나가 WiFi 동글·블루투스 기기·USB를 전부 대체한다.

### 준비

```bash
python3 -m pip install -r requirements.txt      # posix_ipc, flask 필요
```

> `Context` 구조체를 다시 정의하지 않고 `src/backend/api_server.py`의 ctypes 미러를
> import한다. 그래서 Flask도 함께 필요하다. 구조체를 복제하면
> `cli_configurator.py`처럼 필드가 어긋나는 사고(REMAINING_WORK D-2)가 재발한다.

### 사용

```bash
# 주변 WiFi 하나
python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF

# USB 연결 + VPN 켜짐
python3 QA/tools/fake_context.py \
    --device block:SanDisk_Ultra:SN0001:sdb1 --vpn on

# 프로세스 조건
python3 QA/tools/fake_context.py --process /usr/bin/firefox

# 여러 축 동시에
python3 QA/tools/fake_context.py \
    --wifi AA:BB:CC:DD:EE:FF --process /usr/bin/firefox

# 문맥 이탈
python3 QA/tools/fake_context.py --clear

# 현재 내용 확인
python3 QA/tools/fake_context.py --show

# 공유 메모리 정리
python3 QA/tools/fake_context.py --unlink
```

### 옵션

| 옵션 | 대응하는 정책 조건 필드 |
|---|---|
| `--wifi <BSSID>[,...]` | `wifi` |
| `--connected-wifi <BSSID>` | `network` 의 `connected_wifi:<bssid>` |
| `--bt <MAC>[,...]` | `bt` |
| `--connected-bt <MAC>[,...]` | `bt` |
| `--process <경로>[,...]` | `process` |
| `--gw-mac <MAC>` | `network` 의 `gw:<mac>` |
| `--subnet <CIDR>` | `network` 의 `subnet:<cidr>` |
| `--vpn on\|off` | `network` 의 `vpn:on` / `vpn:off` |
| `--device <sub>:<model>:<serial>:<name>[,...]` | `device` |

세부 조정용 옵션이 셋 더 있다. 평소에는 쓸 일이 없다.

| 옵션 | 기본값 | 쓰는 때 |
|---|---|---|
| `--wifi-signal <int>` | `-40` | 신호 세기를 바꿔볼 때. **0 은 거부된다** (아래 주의 3) |
| `--bt-rssi <int>` | `-35` | 〃 |
| `--force` | — | `context_aggregator` 가 떠 있어도 강행 (권장하지 않음) |

`--device`의 인자 형식은 **정책 문자열과 같은 순서**다.

```
정책      device:block:SanDisk_Ultra:SN0001:sdb1
인자             block:SanDisk_Ultra:SN0001:sdb1
```

### 주의 3가지

**1. `context_aggregator`가 떠 있으면 실행이 거부된다.**

둘 다 공유 메모리에 쓰기 때문에 서로 덮어쓴다. aggregator를 먼저 끄고 쓴다.
(`--force`로 강행할 수 있지만 문맥이 계속 덮어써져서 의미가 없다.)

**2. 매 실행은 전체 문맥을 새로 설정한다.**

지정하지 않은 축은 **비워진다.** 누적되지 않는다.

```bash
python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF
python3 QA/tools/fake_context.py --bt 11:22:33:44:55:66
# → 이 시점에 WiFi 는 사라지고 BT 만 남는다
```

두 축을 같이 두려면 한 번에 지정한다.

**3. 신호 세기에 0을 쓸 수 없다.**

`policy_eval.c`의 `wifi_matches()` / `bt_matches()`가 `signal == 0` / `rssi == 0`을
**"목록 끝"으로 보고 순회를 멈춘다.**

```c
/* src/policy_eval.c:93 */
for (int i = 0; i < WIFI_CONTEXT_NEEDED; i++) {
    if (context->Wifis[i].signal == 0) break;   /* ← 0 이면 여기서 끝 */
    if (value_in_csv(list, context->Wifis[i].bssid)) return 1;
}
```

그래서 기본값이 WiFi `-40`, BT `-35`이고, `--wifi-signal 0`을 주면 거부한다.

### 종료 코드

| 코드 | 의미 |
|---|---|
| 0 | 성공 |
| 2 | aggregator 실행 중 / 잘못된 인자 |
| 그 외 | 공유 메모리 접근 실패 (메시지 참조) |

### `--show` 가 검증하는 것

매트릭스 **A1**(구조체 미러 일치)을 부분적으로 확인한다.

```
 세그먼트 크기   6553... B
 sizeof(Context) 6553... B   [OK]
```

`불일치`가 뜨면 `include/caafs_struct.h`와 `src/backend/api_server.py`의 정의가
어긋난 것이다. **이 경우 API가 읽는 문맥 값이 전부 밀려 있다.**

### 문제가 생기면

| 증상 | 원인 / 조치 |
|---|---|
| `posix_ipc 가 없습니다` | `python3 -m pip install -r requirements.txt` |
| `권한 없음` | 이전에 root가 만든 세그먼트. `sudo rm /dev/shm/caafs_context /dev/shm/sem.caafs_sema` |
| `세마포어를 5초 안에 잡지 못했습니다` | 이전 실행이 비정상 종료. `--unlink` 후 재시도 |
| 문맥을 넣었는데 정책이 안 걸린다 | ① 데몬이 그 전에 떠 있었는지 (데몬은 `caf_init`에서 한 번만 attach한다 — 붙은 뒤라면 값 변경은 즉시 보인다) ② 신호 세기가 0은 아닌지 ③ `--show`로 실제 값 확인 |

