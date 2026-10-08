# QA 도구

| 파일 | 역할 |
|---|---|
| `fake_context.py` | 공유 메모리에 가짜 문맥 주입 — 하드웨어 없이 문맥 조건을 만든다 |
| `qa_lib.sh` | e2e 공통 함수(마운트·assert·집계) |
| `fake_wpa_cli.sh` | WiFi 스캔 실패를 스위치처럼 켜고 끈다 — `wifi_detector` 재시도 확인용 |
| `stale_read_probe.py` | 열어 둔 fd 를 잡은 채 **페이지 캐시를 버리며** 읽는다 — `08_stale_read.sh` 가 쓴다 |
| `wifi_survey.sh` | 방 안·복도·옆방에서 스캔해 **WiFi 로 방 안팎이 갈리는지** 잰다 — WiFi 방 단위 구분 계획 0단계 |
| `hold_sema.py` | 세마포어를 **잡고 버티거나(`hold <초>`) 잡은 채 죽는다(`die`)** — 데몬·API 가 멈추지 않는지(`E30`). `show` 로 현재 값 |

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

# AP 별 세기 (방 조건 room: 용) — BSSID=dBm, 없으면 --wifi-signal 값
python3 QA/tools/fake_context.py --wifi "00:11:22:33:44:01=-50,00:11:22:33:44:02=-60"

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

### 신선도 — 값과 별개다

**값(무엇이 잡혔나)과 신선도(감지기가 살아 있나)는 서로 독립이다.** 판정기는 정책이
참조하는 축의 `*_updated_at` 이 임계를 넘으면 조건과 무관하게 차단하므로
(`policy_eval.c:538`), 둘을 따로 만들 수 있어야 실제 상황을 흉내 낼 수 있다.

기본은 **모든 축이 신선하다** — 값을 안 줘도 그렇다. 주변에 AP 가 하나도 안 잡히는
곳에서도 감지기는 "0개"를 계속 보고하기 때문이다. 감지기가 멎은 상태는
`--stale` 로 **명시할 때만** 만들어진다.

| 만들고 싶은 상황 | 명령 |
|---|---|
| 그 AP 가 잡히는 곳에 있다 | `--wifi AA:BB:CC:DD:EE:FF` |
| 다른 곳으로 옮겼다 (이탈) | `--wifi FF:FF:FF:FF:FF:FF` |
| AP 가 안 잡히는 곳에 있다 | `--clear` 또는 `--wifi` 생략 |
| 감지기가 멎어 마지막 값이 굳었다 | `--wifi AA:BB:CC:DD:EE:FF --stale wifi` |
| 감지기가 전부 멎었다 | `--clear --stale all` |

마지막 둘이 **공격 시나리오**다 — 정책을 건드리지 않고 감지기만 죽여 판정을 고정하는
것. 값까지 지워버리면 "조건이 안 맞아 통과"인지 "낡음을 못 봐서 통과"인지 구분되지
않으므로, **값은 남기고 시각만 미는** 수단이 따로 필요하다.

```bash
python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF --stale wifi
#   문맥 설정 완료: wifi=AA:BB:CC:DD:EE:FF
#     낡음(감지기 멎음): wifi — 600초 전으로 설정
```

축 이름은 `wifi`, `connected_wifi`, `bt`, `connected_bt`, `gateway`, `device`,
`process` 일곱이고 `all` 도 쓸 수 있다. 미는 폭은 600초 고정이다 — 축별 임계가
5초(`process`)에서 90초(`wifi`)로 제각각이라 가장 긴 것보다 넉넉히 잡았다.

### 세부 조정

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

값 아래에 축별 신선도도 함께 나온다. **값만 보고는 판정을 예측할 수 없기 때문이다** —
판정기는 조건을 비교하기 전에 그 줄이 참조하는 축의 갱신시각부터 본다.

```
 신선도 — 판정기가 조건보다 먼저 보는 것
   wifi               600초 전       / 임계 90초   [낡음]
   connected_wifi     기록 없음      / 임계 90초   [낡음]
   process                2초 전     / 임계  5초
```

`기록 없음`은 그 축의 감지기가 한 번도 안 뜬 상태이고, 판정기는 이것도 낡음으로 친다.
미래 시각도 마찬가지다. **다만 낡음이 곧 차단은 아니다** — 조건이 `X` 뿐인 정책은
어느 축도 참조하지 않으므로 이 표가 전부 `[낡음]`이어도 영향을 받지 않는다.

임계값은 `policy_eval.c:381-385`와 **같은 값이어야 한다.** 한쪽만 바꾸면 `--show`가
"신선"이라고 한 문맥을 데몬이 막는다.

### 문제가 생기면

| 증상 | 원인 / 조치 |
|---|---|
| `posix_ipc 가 없습니다` | `python3 -m pip install -r requirements.txt` |
| `권한 없음` | 이전에 root가 만든 세그먼트. `sudo rm /dev/shm/caafs_context /dev/shm/sem.caafs_sema` |
| `세마포어를 5초 안에 잡지 못했습니다` | 이전 실행이 비정상 종료. `--unlink` 후 재시도 |
| 문맥을 넣었는데 정책이 안 걸린다 | ① 데몬이 그 전에 떠 있었는지 (데몬은 `caf_init`에서 한 번만 attach한다 — 붙은 뒤라면 값 변경은 즉시 보인다) ② 신호 세기가 0은 아닌지 ③ `--show`로 실제 값 확인 |

---

## `fake_wpa_cli.sh` — WiFi 스캔 실패 주입기

`wifi_detector` 는 스캔이 실패해도 죽지 않고 다음 주기에 재시도한다
(`detector/wifi_detector.c:487`). 그 동작을 사람이 확인하려면 **실패를 만들 수
있어야** 하는데, 동글을 뽑았다 꽂는 방식은 재현이 안 되고 되돌리기도 번거롭다.

감지기는 `wpa_cli` 를 절대경로가 아니라 **이름으로** 부른다(`:77`·`:87`·`:182`).
그래서 PATH 앞에 같은 이름의 스텁을 놓으면 감지기 소스를 건드리지 않고 가로챌 수 있다.

```
PATH=/tmp/caafs_fakebin:$PATH
             │
             └─ wpa_cli (스텁) ─┬─ 모드 파일 있음 → 실패 흉내
                                 └─ 없음          → 진짜 wpa_cli 에 위임
```

### 사용

```bash
bash QA/tools/fake_wpa_cli.sh install     # 스텁 설치 (진짜 경로 자동 탐색)
bash QA/tools/fake_wpa_cli.sh cmd         # 감지기 실행 명령을 받아 직접 실행
bash QA/tools/fake_wpa_cli.sh fail        # 실패 시작
bash QA/tools/fake_wpa_cli.sh ok          # 복구
bash QA/tools/fake_wpa_cli.sh uninstall   # 정리
```

**`sudo` 로 띄울 때 PATH 를 명시해야 한다.** `sudo` 는 `secure_path` 로 PATH 를
갈아치우므로 그냥 띄우면 스텁이 무시된다 — `cmd` 가 출력하는 형태
(`sudo env "PATH=/tmp/caafs_fakebin:$PATH" .../wifi_detector`)로 실행할 것.

### 모드 둘은 결과가 다르다 — 그게 핵심이다

| 모드 | 스텁 출력 | `scan_wifi()` 판정 | 무엇을 보는가 |
|---|---|---|---|
| `fail` | 없음 | **`-1`**(첫 `fgets` 가 NULL) | 감지기가 안 죽고 재시도하는가. 이벤트가 끊겨 `wifi_updated_at` 이 멈추고 90초 뒤 `CONTEXT_TIMEOUT` 이 뜨는가 |
| `empty` | 헤더 2줄, AP 0개 | **성공(0개)** | 실패로 안 잡히는 경로. 이벤트가 계속 나가 **"주변에 AP 가 없다" 가 신선한 문맥으로 흐른다** |

`empty` 는 `wpa_supplicant` 가 죽었을 때 `wpa_cli` 가 오류를 stdout 으로 찍는
상황을 흉내 낸 것이다. 재시도 로직으로는 막히지 않는 모양이라 모드를 나눠 두었다.

### 확인할 것 셋

1. `fail` 중 감지기 화면 1행에 `[WIFI] scan failed (N) - retry next cycle` 이 올라간다
2. `ok` 후 카운터가 0 으로 돌아가고 그 줄이 지워진다
3. `fail` 시작 90초 뒤 WiFi 조건 정책이 막히고, `fuse_log.txt` 의 액션 문자열이
   `CONTEXT_TIMEOUT` 이다 (임계는 `policy_eval.c:381-385`)

### 주의

- 이 도구는 감지기를 **직접 띄우지 않는다.** `sudo` 가 필요하고 curses TUI 라
  대화형이기 때문이다. `cmd` 가 출력하는 줄을 사람이 실행한다
- 모드 파일(`/tmp/caafs_wpa_mode`)은 스텁이 **실행할 때마다 읽는다.** 재설치 없이
  `fail`/`ok` 를 오갈 수 있고, 일반 사용자가 만든 파일을 sudo 로 도는 감지기가
  읽기만 하므로 권한 문제가 없다
- 스텁은 진짜 `wpa_cli` 를 **절대경로로** `exec` 한다. 이름으로 부르면 PATH 앞의
  자기 자신을 다시 불러 무한 재귀가 된다

---

## `wifi_survey.sh` — WiFi 방 구분 현장 측정

`plans/PLAN_wifi_방단위구분_2026-09-20.md` 0단계용이다. 판정식
"(지금 신호 센 위 W개) ∩ (등록 N개) ≥ K, K = min(N,3)" 이 **이 건물에서 방 안팎을
가르는지** 코드 수정 없이 미리 잰다. 감지기·데몬·공유 메모리는 안 쓰고 `wpa_cli` 를
직접 부른다. 실사용자가 돌리는 도구가 아니다 — 실사용 등록은 계획 3단계의 웹 UI 버튼이다.

```
[inside 10회] ──┐
[hall   10회] ──┼─→ QA/.wifi_survey/<장소>.csv ─→ report ─→ 장소별 통과율 / W 별 비교 / 결론
[next   10회] ──┘
```

### 사용

```bash
sudo bash QA/tools/wifi_survey.sh scan inside     # 등록할 방 — 이름은 반드시 inside
sudo bash QA/tools/wifi_survey.sh scan hall       # 복도
sudo bash QA/tools/wifi_survey.sh scan next       # 옆방 (이름은 자유)
bash QA/tools/wifi_survey.sh report               # W=5 로 판정
bash QA/tools/wifi_survey.sh report 7             # W 를 바꿔 상세 보기
bash QA/tools/wifi_survey.sh fingerprint inside deep   # 세기 지문 판정 — 인자 = 방 안 등록 지점들
bash QA/tools/wifi_survey.sh clean                # 결과 지움
```

회당 약 5초(`SCAN_WAIT`), 10회면 장소당 1분 남짓. 인터페이스를 지정하려면 `WIFI_IF=wlan0`.

### report 가 보여주는 것

| 절 | 내용 |
|---|---|
| 상세 | `inside` 스캔의 2/3 이상에서 위 W개에 든 AP 를 등록 목록으로 삼고, 장소별 회차마다 겹침 개수·통과 횟수·연속 불일치 최장 |
| 평균 순위 | 등록 AP 가 장소마다 몇 등인지 — **밖에서도 다 잡히고 순위만 밀렸다면 "구성 같고 순서만 다름"** |
| W 별 요약 | W=3~10 각각의 장소별 통과율 — W 를 몇으로 할지 근거 |
| 결론 | 방 안 통과 ≥ 90% + 연속 불일치 < 2 + 밖 통과 ≤ 10% 면 "갈린다". 기준은 참고용이고 표를 직접 본다 |
| `fingerprint` | 등록 지점들의 AP별 평균 세기(지문)와 회차별 거리(dB) — 장소별 최소/평균/최대, 임계 T 별 열림 수. 포화 의심 AP 제외 결과도 따로. 설계는 `plans/PLAN_wifi_세기지문_방구분_2026-09-23.md` |

### 주의

- `csv` 에 **이 건물 AP 의 BSSID·SSID 가 그대로 남는다.** `.gitignore` 에 `QA/.wifi_survey/` 로 들어가 있다
- 같은 장소를 다시 `scan` 하면 이어서 기록한다. 새로 재려면 그 `csv` 를 지운다
- `wifi_detector` 가 떠 있으면 둘 다 scan 을 요청해 간섭할 수 있다 — 끄고 재는 편이 낫다
- `sudo` 로 돌아도 결과 폴더는 원래 사용자 소유로 돌려 놓는다(`SUDO_USER`)
