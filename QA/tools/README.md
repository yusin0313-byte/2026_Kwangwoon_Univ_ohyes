# QA 도구

| 파일 | 역할 |
|---|---|
| `fake_context.py` | 공유 메모리에 가짜 문맥 주입 — 하드웨어 없이 문맥 조건을 만든다 |
| `qa_lib.sh` | e2e 공통 함수(마운트·assert·집계) |
| `auto_close_probe.sh` | `auto_run`/`auto_close` 를 **USB 없이** 재현하고 창 개폐를 자동 판정 |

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

---

## `auto_close_probe.sh` — auto_close 실측기

`auto_run` 으로 열린 창이 문맥 이탈 시 실제로 닫히는지를 **USB·WiFi 동글 없이**
재현하고, 창이 뭐가 생기고 뭐가 사라졌는지 스크립트가 직접 센다.

`fake_context.py` 가 문맥을 만들어 주므로 하드웨어가 필요 없다. 다만
**auto_close 는 창을 닫는 기능이라 GUI(X11) 세션은 대체 불가**다.

```bash
bash QA/tools/auto_close_probe.sh                     # .txt 하나로 빠르게
bash QA/tools/auto_close_probe.sh --pdf               # PDF 도 같이 (Evince)
bash QA/tools/auto_close_probe.sh --file ~/보고서.odt  # LibreOffice 확인
```

### 무엇을 대신해 주는가

`manual_qa.sh` §7 은 사람이 USB 를 꽂았다 뺐다 하며 창을 눈으로 세야 했다.
이 스크립트는 그 과정을 전부 대신한다.

| 사람이 하던 것 | 스크립트가 하는 것 |
|---|---|
| USB 꽂기 | `fake_context.py --device block:QA_PROBE:...` |
| USB 빼기 | `fake_context.py --clear` |
| 창이 열렸나 보기 | 진입 전후 `wmctrl -lpx` 스냅샷 차집합 |
| 창이 닫혔나 보기 | 이탈 후 스냅샷에 그 창 ID 가 남았는지 |
| 무관한 창이 죽었나 | 진입 전 창 중 사라진 것을 센다 |
| `[auto_close]` 줄 읽기 | 로그에서 해당 구간만 뽑아 리포트에 넣는다 |

### 시나리오 두 가지

| 이름 | 상황 | 왜 |
|---|---|---|
| `A_clean` | 아무것도 안 연 상태에서 진입/이탈 | 평소 경로. 여태 PASS 였다 |
| `B_preopen` | **같은 파일을 먼저 직접 열어둔 뒤** 진입/이탈 | 2026-08-18 §7 에서 창 2개가 그대로 남던 그림 |

### 읽는 법

```
  시나리오       열림   닫힘     남음   부수피해
  A_clean          1      1        0          0
  B_preopen        1      0        1          0
```

- **남음** — `auto_close` 가 자기가 연 창을 못 닫았다
- **부수 피해** — 진입 전부터 있던 창이 사라졌다. `pkill` 폴백이 남의 창까지
  죽인 것이다. **남음보다 이쪽이 더 나쁘다**

둘 다 `0` 이면 정상이다. `process fallback` 이 로그에 보이면 창 추적에
실패했다는 뜻이므로, 그때는 남음이 0 이어도 원인을 봐야 한다.

### 옵션

| 옵션 | 설명 |
|---|---|
| `--file <경로>` | 시험할 파일 추가 (반복 가능). 확장자마다 다른 앱이 뜬다 |
| `--pdf` | `/usr/share` 에서 PDF 를 하나 찾아 자동 추가 |
| `--clean-only` / `--preopen-only` | 한쪽 시나리오만 |
| `--api-port <N>` | `api_server` 포트 (기본 5000) |
| `--no-api` | `api_server` 를 이미 띄워 뒀다 |
| `--wait <초>` | 진입/이탈 후 관찰 대기 (기본 15 — `external_app` 재스캔이 10초 주기) |
| `--keep` | 픽스처·정책·문맥을 남긴다. 손으로 더 만져볼 때 |

### 전제

- **`context_aggregator` 가 떠 있으면 거부한다.** 먼저 `./test.sh stop`
- **`external_app.py` 가 이미 떠 있어도 거부한다.** 두 개가 같은 정책을 집행하면
  창이 두 번 열려 판정이 무의미해진다. 이 스크립트가 직접 띄운다
- **FUSE 데몬은 필요 없다.** `external_app` 은 백업 디렉터리(`/tmp/fuse_root`)를
  직접 스캔하고 `xdg-open` 도 백업 경로의 파일을 연다
- X11 이어야 한다. Wayland 면 `wmctrl` 이 전부 실패한다
- 빈 파일을 `.pdf` 로 이름만 바꾸면 뷰어가 안 연다. **진짜 파일**을 줘야 한다

### 산출물

| 경로 | 내용 |
|---|---|
| `QA/.last_auto_close_probe.md` | 리포트 (요약표 + 시나리오별 로그) |
| `QA/.autoclose_probe/external_app.log` | `external_app.py` 전체 출력 |
| `QA/.autoclose_probe/*_[0123]_*.txt` | 단계별 `wmctrl -lpx` 스냅샷 |

정리는 자동이다 — 자기가 띄운 프로세스만 내리고, 픽스처를 지우고, 문맥을 비운다.
Ctrl-C 로 나가도 거기까지의 결과가 리포트에 남는다.
