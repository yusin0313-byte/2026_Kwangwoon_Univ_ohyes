# WiFi 로 장소를 감지하는 원리

CAAFS 가 GPS 없이 "지금 이 노트북이 어느 장소에 있는가" 를 WiFi 로 판정하는 방법을 설명한다.
감지 → 판정 → 액션까지 모듈 흐름과 핵심 로직의 의사코드, 실측으로 본 정밀도 한계(8절)를 담는다.
상세 의사코드·상수 표·소스 위치·비교 표는 [부록](#부록) 에 있다.

> 정본 관계 — 현재 규칙·한계·계획의 정본은 `Doc/claude/WiFi_장소판정.md` 와
> `plans/PLAN_wifi_장소판정_2026-09-30.md` 다. 이 문서는 동작 원리 설명서다.

---

## 1. 한 줄 원리

**공유기는 벽에 고정돼 있다.** 그래서 같은 자리에 서면 "어떤 공유기가 / 얼마나 세게" 잡히는지가
늘 비슷하다. 이 조합을 그 장소의 **지문** 으로 쓴다.

```
   [AP-A] -45dBm          복도       [AP-C] -70dBm
       \                               /
        \      ┌────── 504호 ──────┐  /
         \     │   노트북 (감지)    │ /
          ─────│                   │/
               └───────────────────┘
                         |
                      [AP-B] -60dBm

  504호 안:  A=-45, B=-60, C=-70          ← 504호의 "지문"
  복도:      A=-55, B=-75, D=-50(새 AP)   ← 지문과 다르다 → 방 밖
```

---

## 2. 두 가지 방식

| | ① K-of-N | ② 방 지문 |
|---|---|---|
| 정책 필드 | `wifi` = `min3,aa:..,bb:..,…` | `network` = `room:504호~보통~<지문>` |
| 질문 | 등록한 AP 중 **K 대 이상 보이나?** | 지금 세기 패턴이 **등록 때와 가까운가?** |
| 보는 것 | 있다/없다 | AP 별 dBm 차이 |
| 구분 단위 | 건물·층 | 방 |
| 반응 시간(벗어남) | 약 5~20초 | 약 20~35초 |
| 상태 | 우분투 확인 완료 | 판정 코드·e2e 확인. **실제 방 안·밖 구분은 미확인**(`QA/수동_체크리스트.md` §5-3) |

비유하면 ① 은 **출석 체크**("우리 반 친구 N 명 중 K 명이 보이면 우리 교실"),
② 는 **목소리 크기 비교**("친구들 목소리가 들리는 크기 조합이 교실에서 들었던 것과 같은가") 다.

---

## 3. 모듈 간 흐름 (감지 → 판정 → 액션)

```
┌──────────────────────┐
│ wifi_detector (sudo) │  15초마다: wpa_cli scan → 5초 대기 → scan_results
│ detector/            │  · 세기순 정렬, -80dBm 미만 버림
│   wifi_detector.c    │  · 매 주기 bss_expiration_scan_count 1 (사라진 AP 바로 제거)
└──────────┬───────────┘
           │ DGRAM_Event(WIFI) — Unix 소켓 /tmp/aggregator_sock.sock
           ▼
┌──────────────────────┐
│ context_aggregator   │  shm_update_wifi(): 상위 16개 → Context.Wifis[16]
│                      │                     wifi_updated_at = 지금
└──────────┬───────────┘
           │ 공유 메모리 /caafs_context (+ 세마포어 /caafs_sema)
           │
   ┌───────┴──────────────────────┬───────────────────────────────┐
   ▼                              ▼                               ▼
┌────────────────────┐   ┌────────────────────────┐   ┌──────────────────────┐
│ caafs_daemon (FUSE)│   │ api_server.py (Flask)  │   │ external_app.py      │
│                    │   │                        │   │                      │
│ ctx_watch 0.2초:   │   │ 스캔 버퍼(최근 10개)   │   │ 10초마다:            │
│  방 스캔 이력 3개  │   │ ↓                      │   │  RoomJudge 로 판정   │
│  세대 증가         │   │ 방 등록 → 지문 생성    │   │  auto_run → xdg-open │
│                    │   │ 정책 저장 → xattr      │   │  auto_close → 창 닫기│
│ 파일 접근마다:     │   └───────────┬────────────┘   └──────────────────────┘
│  resolve_policy    │               │ user.cafs.policy xattr (백킹 파일)
│  → policy_eval_line│◀──────────────┘
│    ① 신선도 90초   │
│    ② wifi/room 판정│
│    ③ match/mismatch│
└─────────┬──────────┘
          │ 판정 결과
          ├─▶ syscall 거부: -EACCES (deny) / 쓰기 거부 (read_only) / -ENOENT (hide)
          ├─▶ /tmp/caafs_ext_sock → external_app 팝업 ("접근 차단")
          └─▶ /tmp/caafs.sock (최소 3초 간격) → Nautilus 새로고침 (hide 반영)
```

### 단계별 요약

| 단계 | 모듈 | 하는 일 |
|---|---|---|
| 1. 감지 | `wifi_detector` | 주변 AP 의 BSSID·세기 수집, -80dBm 미만 제거 |
| 2. 집계 | `context_aggregator` | 공유 메모리에 상위 16개와 갱신시각 기록 |
| 3. 등록 | 웹 UI → `api_server.py` | 방 안에서 [등록] → 스캔 3회 이상 모아 지문 생성 → 정책 xattr 에 저장 |
| 4. 판정 | `caafs_daemon` (`policy_eval.c`) | 파일 접근 때마다 신선도 → 조건 → mode 순으로 평가 |
| 5. 액션 | `caafs_daemon` / `external_app.py` | 접근 거부·숨김·팝업 / 파일 자동 열기·닫기 |

---

## 4. 방식 ① K-of-N

### 정책 예
```
wifi = min3,aa:bb:cc:00:00:01,aa:bb:cc:00:00:02,dd:ee:ff:00:00:01,11:22:33:00:00:01
       └ K=3 ┘ └──────────────── 등록 AP N=4 ───────────────────────────────┘
```

### 판정 의사코드 (`policy_eval.c` `wifi_matches()`)
```
function wifi_matches(condition, context):
    K, registered = parse(condition)          # "min3,..." → K=3
    counted = {}                              # 기기 키 집합
    for ap in context.Wifis (세기 상위 16개):
        if ap 이 로컬 관리 MAC:  continue     # 휴대폰 핫스팟 등 → 들고 다니는 AP
        if ap.bssid ∉ registered: continue
        counted.add(ap.bssid 앞 5바이트)      # 한 공유기의 2.4G/5G/게스트 = 1대
    return |counted| >= K
```

### 왜 이렇게 하나

| 규칙 | 이유 |
|---|---|
| 로컬 관리 MAC 제외 (첫 바이트 `& 0x02`) | 핫스팟은 사람을 따라 움직인다. 세면 핫스팟만 켜도 "그 장소" 가 된다 |
| 앞 5바이트가 같으면 1대 | 공유기 한 대가 SSID 마다 BSSID 를 따로 뿌린다. 따로 세면 "3대" 가 실제 1대일 수 있다 |
| K < N (여유 남기기) | 스캔 한 번에 AP 하나쯤은 자주 빠진다. 웹 UI 기본값: n=3 → K=2, n≥4 → K=3 |

**한계** — 있다/없다만 보므로, 옆방·복도에서도 같은 AP 가 -80dBm 보다 세게 K 대 보이면 구분하지 못한다.

---

## 5. 방식 ② 방 지문

### 5-1. 등록: 지문 만들기

#### 스캔 버퍼
`api_server.py` 는 [등록] 버튼과 상관없이 **백그라운드에서 스캔을 계속 모아 둔다**(최근 10개 ≈ 2.5분).
새 스캔이 맨 앞 `[0]` 에 들어가고 오래된 것은 밀려난다.

```
버퍼:  [0]      [1]      [2]      [3]      [4]   ...
       방금     15초 전  30초 전  45초 전  60초 전
```

#### 스캔 고르기 — "방금 스캔과 비슷한 것만"
복도를 걸어 들어와 바로 [등록] 을 누르면 버퍼에 **복도 스캔이 섞여 있다**. 전부 평균 내면 지문이
"방과 복도의 중간" 이 되어 안팎이 안 갈린다. 그래서:

1. **기준 = `[0]`** (버튼 누른 순간은 방 안이라고 본다)
2. `[1]`, `[2]`, … 순서로 과거로 가며 `[0]` 과의 **거리**(5-2 의 계산과 같다)를 잰다
3. 거리 ≤ T_in(보통 10) 이면 같은 곳 → 넣는다
4. 처음 T_in 을 넘는 스캔에서 **멈춘다** — 거기서부터는 다른 곳

```
          [0]방금  [1]      [2]      [3]복도   [4]복도
AP-A      -45      -46      -44      -55       -58
AP-B      -60      -61      -59      -75       -78
AP-D      (없음)   (없음)   (없음)   -50       -52   ← 복도에서만 세게 보임

[0]과 거리:  —      1.0      1.0      ~25      ~27
판정:       기준    넣음     넣음     멈춤 ✋
```

> **"16개 중 하나라도 다르면 멈추나?" → 아니다.** 거리는 AP 별 차이의 **평균 하나** 다.
> AP 하나의 차이는 최대 30 으로 자르므로 한두 대가 튀어도 평균은 거의 안 움직인다.
> 15대가 1dBm, 1대가 60dBm 차이면 (15 + 30) / 16 ≈ 2.8 → 같은 곳.
> T_in 을 넘으려면 대략 **AP 전체가 평균 10dBm 이상** 달라져야 한다.

#### 3개가 안 되면 → `pending`
모인 스캔이 3개 미만이면 서버는 지문을 못 만들고 응답에 `"status": "pending"` 과 번호표 `ref` 를 준다.
**"접수는 됐고 아직 준비 중"** 이라는 뜻이다 (택배 조회의 "배송 준비 중").

```
브라우저                                  서버
   │ POST /api/room-capture {name,range} ─▶│ 지문 시도 → 방 안 스캔 1개, 실패
   │◀──── {ref:"a1b2…", status:"pending"}  │ ref 로 요청 보관
   │ (5초 대기)                             │ …그사이 새 스캔 쌓임
   │ GET /api/room-capture/a1b2…  ────────▶│ 다시 시도 → 2개, 실패
   │◀──── {status:"pending"}               │
   │ (5초 대기) …                           │
   │ GET /api/room-capture/a1b2…  ────────▶│ 다시 시도 → 3개, 성공
   │◀──── {status:"ready", ap_count:12}    │ 지문은 서버 메모리에만
```

- 스캔이 15초에 하나씩이라 방 안에서 **30~45초** 기다리면 `ready` 가 된다
- 브라우저는 5초 간격으로 최대 24번(약 2분) 묻는다. 404 면(30분 만료·서버 재시작) `expired`
- 정책 저장 때 서버가 `room:504호@ref` 를 실제 지문으로 바꿔 xattr 에 넣는다.
  **지문(BSSID·세기)은 위치 정보라 브라우저로 내보내지 않는다** — 응답에는 `room:504호` 만 나간다

#### 지문 만들기
고른 스캔(3개 이상)에서 **절반 이상 회차에 보인 AP** 만 남기고 평균 세기(안 보인 회차는 -95)를 낸다.
센 순으로 최대 16개.

```
room:504호~보통~aabbcc000001=-45;aabbcc000002=-60;ddeeff000001=-70;…
     └이름┘ └범위┘ └──────────── BSSID12자리=dBm ; … ─────────────┘
```

### 5-2. 판정: 지금 방 안인가

#### ① 노이즈 줄이기 — 최근 3회 중앙값
데몬은 `wifi_updated_at` 이 바뀔 때마다 스캔을 이력 3칸에 쌓고, AP 별 **중앙값** 으로 판정한다.
3회 중 1회만 보인 AP 는 버린다. 몸이 한 번 신호를 가렸다고 판정이 흔들리지 않게 하기 위해서다.

#### ② 거리 계산
```
거리 = Σ min(|지금 세기 − 지문 세기|, 30)  /  항목 수

  · 지문 AP 가 지금 안 보이면 지금 세기 = -95
  · 지문에 없는데 지금 -75dBm 이상으로 세게 보이는 AP 도 항목에 넣는다
    (차이 = |세기 − (-95)|)  ← 복도에서만 보이는 AP 가 "밖" 의 증거
```

#### ③ 3상태 판정 — 문턱에서 깜빡이지 않게
```
 거리:  0 ────── T_in ══════ T_out ────── 30
        │  안   │ 사이(직전 유지)│  밖   │

 범위   T_in  T_out
 좁게    8     12
 보통   10     14   ← 2026-09-30 연구실 실측: 방 안 ≤7.6, 밖 ≥17.1
 넓게   12     16
```

문 앞에 서 있으면 거리가 11~13 을 오간다. 그때마다 잠금/해제가 바뀌지 않도록 **사이 구간에서는 직전
상태를 유지** 한다. 직전 상태는 지문별로 데몬이 들고 있고, 데몬이 새로 뜨면 "밖" 에서 시작한다(fail-close).

---

## 6. 판정이 파일에 걸리는 순서

```
파일 open / read / readdir …
   │
   ▼ resolve_policy(): 파일 → 부모 → 루트 순으로 정책 탐색
   ▼ policy_eval_line(): 정책 한 줄마다
       ① 신선도  — 이 줄이 쓰는 축의 updated_at 이 임계를 넘었나?
                   wifi·room 은 wifi_updated_at 90초. 넘으면 즉시 DENY (CONTEXT_TIMEOUT)
       ② 조건    — 시간 AND wifi_matches AND … AND network(room 포함)
       ③ mode    — match: 조건이 맞으면 적용 / mismatch: 하나라도 어긋나면 적용
   ▼
   DENY → -EACCES + 팝업 / DENY_HIDE → 목록에서 숨김 / READ_ONLY → 쓰기만 거부
```

**예** — `network = room:504호~…`, `action = deny`, `mode:mismatch`
→ "504호 **밖** 에서는 이 파일을 못 연다".

①이 먼저인 이유: WiFi 감지기를 죽이면 공유 메모리의 마지막 값("방 안")이 굳는다.
신선도를 먼저 보지 않으면 **감지기를 꺼서 판정을 얼리는 우회** 가 된다.

---

## 7. 벗어나면 몇 초 뒤에 액션이 되나

### 방 지문(②) — 약 20~35초

```
t=0    방을 나감
       ├─ 0~15초   다음 스캔 시작까지 대기     (15초 주기)
       ├─ +5초     결과 → 공유 메모리          이력 [밖, 안, 안] → 중앙값 "안"
       ├─ +15초    다음 스캔 결과              이력 [밖, 밖, 안] → 중앙값 "밖"
       ▼
t≈20~35초   판정 "밖" (거리 ≥ T_out 일 때)
```

중앙값이 "밖" 으로 넘어가려면 **밖 스캔이 2번** 쌓여야 해서 한 주기만큼 늦다.
스캔 한 번 튀는 것에 잠기지 않는 대가다.

### 판정이 바뀐 뒤 추가 지연

| 액션 | 추가 지연 | 이유 |
|---|---|---|
| `deny`/`read_only` — 새로 열기 | 거의 0 | 매 syscall 마다 판정 |
| 이미 열어 둔 fd 의 `read` | ≤ 약 1초 | read 캐시 TTL 1초. 단 커널 페이지 캐시에서 나오는 read 는 못 막음(`E27`) |
| `hide` — 파일 관리자에서 사라짐 | ≤ 약 3초 | Nautilus 새로고침 최소 간격. 그사이 클릭해도 `deny` 로 막힘 |
| `auto_close` — 창 닫기 | +0~10초 | `external_app` 이 10초마다 검사 → 총 약 20~45초 |

### 늦어지거나 안 바뀌는 경우
- **문 바로 앞**: 거리가 T_in~T_out 사이면 직전 "안" 유지. 더 멀어져야 "밖" (의도된 동작)
- **천천히 걸어 나감**: 첫 밖 스캔에 방 안 세기가 섞여 한 주기 더 늦을 수 있다
- **감지기가 죽음**: 90초 뒤 신선도에서 `CONTEXT_TIMEOUT` 으로 차단

### K-of-N(①) — 약 5~20초
중앙값 없이 스캔 한 번만 본다. 대신 복도에서도 K 대가 보이면 아예 안 바뀐다.

### 더 빠르게 하려면
`WIFI_SCAN_INTERVAL_SEC`(15) 와 `ROOM_HISTORY`(3) 를 줄이면 된다. 대가는 연결된 WiFi 통신 방해·
판정 깜빡임 증가 — 실측을 보고 정한다.

---

## 8. 정밀도 — 어디까지 구분되나

### 8-1. dB 차이를 거리로 바꾸면

세기는 거리의 로그로 줄어든다(`감쇠 = 10·n·log10(거리 비)`, 실내 n ≈ 3).
**10 dB ≈ 거리 약 2배** 또는 **콘크리트 벽 하나**다.

| 장애물 | 감쇠(2.4/5 GHz 대략) |
|---|---|
| 사람 몸 | 3~5 dB |
| 나무 문·석고보드 | 3~6 dB |
| 벽돌 벽 | 6~10 dB |
| 콘크리트 벽 | 10~15 dB |
| 층간 바닥 | 15~25 dB |

CAAFS 의 "거리 10" 은 AP 하나의 10 dB 가 아니라 **지문 AP 전체의 평균 차이** 다.
가만히 있어도 거리 5~9 가 나오고(스캔마다 AP 별 ±3~5 dB), 벽을 넘으면 14 이상이 된다 —
T_in 10 은 "흔들림보다 크고 벽 하나보다 작은 선" 이다.

### 8-2. 실측으로 본 한계 (2026-10-07 재분석 — 연구실 09-23·집 09-30 원자료, 현재 구현 파이프라인)

| 구분 | 결과 | 뜻 |
|---|---|---|
| 등록 자리 ↔ 방 밖 | 연구실 틈 8.3, 집 틈 9.3 | **버튼 한 번 등록으로 방 밖과 갈린다** |
| 등록 자리 ↔ 같은 방 다른 자리 | 연구실 `deep` 11.3~17.2, 집 `corner` 13.8~20.3 (등록 자리 최대 9.5 / 9.1) | **몇 m 떨어진 자리도 이미 "다른 곳" 으로 갈린다** |
| 같은 자리, 몸 방향만 바꿈 | 집 `desk_body` 12.0~16.8 | **몸을 돌려도 몇 m 옮긴 만큼 변한다** |
| 문 열어 둠 | 집 `desk_open` 8.9~15.5 | 문을 열면 방 밖에 가까워진다 |
| 방 안 전체 ↔ 방 밖 | 연구실 틈 0.7, 집 틈 -1.8 | **한 지점 등록으로는 방 전체를 못 덮는다** |

(틈 = 방 밖 최소 − 방 안 최대. 0 이하면 겹친다)

- **미터 단위(±2~3 m) 판정의 한계는 "신호가 안 변해서" 가 아니라 "이동과 몸 방향을 구분 못 해서" 다.**
  같은 자리에서 몸만 돌려도 AP 마다 -6~-12 dB 로 제각각 바뀌어, 3 m 이동과 같은 크기의 변화가 난다
- 같은 이유로 "방 하나" 를 덮으려면 방 안 여러 자리(자세 포함)를 지문으로 가져야 한다 —
  연구실은 두 자리를 지문으로 두면 틈 10.3(3-A, 상대 비교·HP 프린터 제외 조건), 집은 `desk`+`corner` 로도 1.6(3-B)
- **집처럼 공유기가 방 밖 한쪽에 몰린 작은 방은 WiFi 만으로 방 전체를 가르기 어렵다**

### 8-3. "상위 N개만 쓰기" 는 효과가 없다 (2026-10-07 오프라인 비교 — 현행 16개 유지)

지문·현재 스캔을 센 순 상위 N 개로 잘라 비교했다(전체 표는 [부록 D](#부록-d-상위-n개-비교-전체-표)).

| N | 연구실 등록자리 / 방안전체 틈 | 집 등록자리 / 방안전체 틈 |
|---|---|---|
| 3 | 23.0 / 7.3 | -7.2 / -13.9 |
| 4 | 13.2 / 4.6 | 1.2 / -9.9 |
| 6 | 8.9 / 0.6 | 5.5 / -3.2 |
| 16 (현행) | 8.3 / 0.7 | 9.3 / -1.8 |

- 필터(하한 -80·로컬 관리 MAC 제외) 뒤 **실제 지문 AP 는 집 약 6개, 연구실 약 10개** 라 N ≥ 10 은 현행과 같다 —
  "16개 평균이라 희석된다" 는 이 데이터에서 성립하지 않는다
- 집은 N 을 줄일수록 나빠진다. 연구실은 N = 3~4 에서 좋아지지만 9회 표본이고 바로 앞 AP(-18 dBm) 하나에 좌우된다
- N 을 바꾸면 거리 크기가 달라져 T_in/T_out 도 다시 잡아야 한다

### 8-4. 문헌 수치 — WiFi RSSI 지문 측위 (2026-10-07 검색)

| 사례 | 환경 | 오차 |
|---|---|---|
| RADAR (Microsoft, 2000) | 사무실 한 층 | 중앙값 2.94 m (추적 보정 2.37 m) |
| Horus (2005) | 작은 실험장, 촘촘한 학습 | 중앙값 0.39~0.5 m |
| EvAAL-ETRI 2015 (IPIN, UJIIndoorLoc) | 3개 건물·여러 층, 공정 비교 | 우승권 평균 6.2 m(층 오판 벌점 포함) |

공간 곳곳을 촘촘히 학습해도 **0.5~6 m**, 환경과 학습 밀도에 크게 좌우된다. CAAFS 는 한 지점 등록 +
문턱 하나라 미터 측위가 아니라 **벽으로 나뉜 방** 을 목표로 한다.

출처: [A Survey of Indoor Localization Systems and Technologies](https://arxiv.org/pdf/1709.01015) ·
[DorFin](https://ar5iv.arxiv.org/html/1308.6663) ·
[Deep Learning Methods for Fingerprint-Based Indoor Positioning: A Review](https://arxiv.org/pdf/2205.14935) ·
[The 2015 EvAAL–ETRI competition](https://repositori.uji.es:443/xmlui/handle/10234/166495)

---

## 부록

### 부록 A. 상세 의사코드

#### A-1. 감지 (`detector/wifi_detector.c`)
```
main():
    timer = 15초 주기
    loop:
        wait(timer)
        set_bss_expiration()                     # wpa_cli set bss_expiration_scan_count 1
        wifis = scan_wifi()
        if wifis 실패:
            연속 실패 수 += 1                     # 보내지 않음 → wifi_updated_at 멈춤 → 90초 뒤 stale
            continue
        connected = scan_connected_wifi()
        send_wifi_context(wifis, connected)      # DGRAM_Event → aggregator

scan_wifi():
    memset(wifis, 0)                             # 이전 결과 잔재 제거
    system("wpa_cli scan")
    sleep(5)                                     # 스캔 완료 대기
    lines = popen("wpa_cli scan_results")
    wifis = parse(lines)                         # bssid, signal, ssid
    qsort(wifis, 세기 내림차순)
    n = count_above_floor(wifis)                 # -80dBm 이상인 앞부분
    나머지는 0 으로 둔다                         # "빈 항목 = 목록 끝" 계약
```

#### A-2. 집계 (`src/context_aggregator.c`)
```
handle_event(ev):
    if ev.type == WIFI:
        sem_wait(/caafs_sema)
        shm_update_wifi(ev.Wifis, ev.connected_Wifi, now):
            memset(ctx.Wifis, 0)
            memcpy(ctx.Wifis, ev.Wifis, 16개)
            ctx.wifi_updated_at = now
            ctx.connected_Wifi = ev.connected_Wifi
            ctx.connected_wifi_updated_at = now
        sem_post(/caafs_sema)
```

#### A-3. 방 등록 (`src/backend/api_server.py`, `src/room_match.py`)
```
# 백그라운드 스레드 (5초마다)
room_scan_observe(ctx):
    if ctx.updated_at.wifi 가 마지막과 같음: return     # 같은 스캔
    scans.insert(0, scan_from_context(ctx))             # 로컬 MAC·-80 미만 제외
    scans = scans[:10]

POST /api/room-capture {name, range}:
    검사(name, range)
    entry = {name, range, token: None}
    try_build(entry)
    ref = 무작위 16자
    captures[ref] = entry
    return public(ref, entry)                           # status = token ? "ready" : "pending"

GET /api/room-capture/<ref>:
    entry = captures[ref] or 404
    if entry.token 없음: try_build(entry)                # 그사이 쌓인 스캔으로 재시도
    return public(ref, entry)

build_fingerprint_token(name, range, scans):
    T_in = 범위별 임계
    chosen = [scans[0]]
    for s in scans[1:]:
        if distance(scans[0], s) > T_in: break           # 여기부터 다른 곳
        chosen.append(s)
    if len(chosen) < 3: return None                      # → pending
    for bssid in chosen 에 나온 AP:
        if 보인 회차 × 2 < len(chosen): 버림
        avg[bssid] = (보인 세기 합 + (-95) × 안 보인 회차) / len(chosen)
    top = avg 를 센 순 16개
    return "room:" + name + "~" + range + "~" + join(";", bssid=dBm)

# 정책 저장 시
resolve_room_tokens(network):
    "room:이름@ref" → captures[ref].token
    "room:이름"     → 같은 범위의 기존 정책에서 같은 이름 토큰 찾기
```

#### A-4. 방 판정 (`src/fuse_passthrough.c`, `src/room_match.c`)
```
# ctx_watch 스레드, 0.2초마다
ctx_watch():
    snap = shm_snapshot()
    room_history_observe(snap)                           # 새 스캔이면 history 에 push (3칸)
    if 값 변화 or 낡음 변화 or 분 경계: ctx_generation++  # read 캐시 무효화

daemon_room_judge(token, ctx):                           # policy_eval 에 콜백으로 등록됨
    fp = room_parse_token(token)
    lock
    room_history_observe(ctx)
    now = room_scan_median(history)                      # 3개 중 2회 이상 보인 AP 의 중앙값
    d = room_distance(fp, now)
    slot = states[hash(token)] or 새 칸(inside = 0)      # 처음 보는 지문 = 밖
    slot.inside = room_next_inside(slot.inside, d, fp)
    unlock
    if 상태 바뀜: log("[ROOM] 이름 IN/OUT distance=…")   # BSSID 는 안 남긴다
    return slot.inside

room_distance(fp, now):
    total, keys = 0, 0
    for ap in fp.aps:
        cur = now[ap.bssid] if 있으면 else -95
        total += min(|cur − ap.dbm|, 30);  keys += 1
    for ap in now.aps:
        if ap.dbm >= -75 and ap ∉ fp:
            total += min(|ap.dbm − (−95)|, 30);  keys += 1
    return total / keys

room_next_inside(prev, d, fp):
    if d <= fp.t_in:  return 1
    if d >= fp.t_out: return 0
    return prev                                          # 사이 구간
```

#### A-5. 정책 한 줄 평가 (`src/policy_eval.c`)
```
policy_eval_line(line, ctx):
    fields = parse(line)                                 # 조건 9필드 + option + weekdays + mode
    if 형식 오류(wifi min 토큰, room 토큰 포함): return ALLOW   # 잘못된 줄은 무시
    if policy_context_timeout(참조하는 축만, ctx, now):
        return DENY (action = "CONTEXT_TIMEOUT")
    all = schedule_matches() and wifi_matches() and bt_matches()
          and process_matches() and network_matches()   # room: 토큰은 여기서 daemon_room_judge
          and device_matches()
    applies = (mode == mismatch) ? (조건 있음 and not all) : all
    if not applies: return ALLOW
    return action 에 따라 DENY / DENY_HIDE / READ_ONLY / SHOW / AUTO_RUN

network_matches(list, ctx):
    접두어(gw/subnet/vpn/connected_wifi/connected_bt/room)별로 묶는다
    종류 사이는 AND, 같은 종류 안은 OR
```

#### A-6. 액션 (`src/fuse_passthrough.c`, `src/external_app.py`)
```
caf_open(path):
    st = resolve_policy(path)
    if st ∈ {DENY, DENY_HIDE}: 팝업 전송; return -EACCES
    if st == READ_ONLY and 쓰기 모드: 팝업 전송; return -EACCES
    열기

caf_read(path):
    st = read_policy_status(path)                        # (세대, 경로) 캐시, TTL 1초
    if 차단: return -EACCES

caf_getattr / caf_readdir:
    DENY_HIDE 면 -ENOENT / 목록에서 제외

# external_app.py, 10초마다
_monitor_tick(registry, ctx):
    for 파일, 정책 in registry (백킹 /tmp/fuse_root 스캔):
        if 참조 축 낡음: 판단 불가 → 안 열고, auto_close 창은 닫음
        match = 시간 and wifi and … and network(ROOM_JUDGE.inside 포함)
        if match and 아직 안 열림: xdg-open
        if not match and auto_close and 열려 있음: 창 닫기(.docx/.pptx 는 UNO 로 저장 후)
```

### 부록 B. 상수 표

| 상수 | 값 | 위치 | 뜻 |
|---|---|---|---|
| `WIFI_SCAN_INTERVAL_SEC` | 15 | `detector/wifi_detector.c:35` | 스캔 주기 |
| (스캔 대기) | 5초 | `wifi_detector.c:141` | `wpa_cli scan` 후 결과 대기 |
| `WIFI_SIGNAL_FLOOR` | -80 | `include/caafs_struct.h:43` | 이보다 약한 AP 는 안 보냄 |
| `WIFI_CONTEXT_NEEDED` | 16 | `caafs_struct.h:36` | 공유 메모리 WiFi 칸 수, K 상한 |
| `WIFI_TIMEOUT_SEC` | 90 | `src/policy_eval.c:630` | wifi·room 신선도 임계 |
| `WIFI_DEVICE_KEY_LEN` | 14 | `policy_eval.c:286` | BSSID 앞 5바이트 = 같은 AP |
| `ROOM_HISTORY` | 3 | `include/room_match.h:24` | 중앙값 낼 최근 스캔 수 |
| `ROOM_MISSING_DBM` | -95 | `room_match.h:26` | 안 보인 AP 의 세기 |
| `ROOM_DIFF_CAP` | 30 | `room_match.h:27` | AP 하나의 차이 상한 |
| `ROOM_NEW_AP_DBM` | -75 | `room_match.h:28` | 지문에 없는 AP 를 거리에 넣는 기준 |
| `ROOM_MAX_APS` | 16 | `room_match.h:23` | 지문 AP 수 상한 |
| T_in / T_out | 8/12, 10/14, 12/16 | `src/room_match.c:49` | 좁게 / 보통 / 넓게 |
| `ROOM_STATE_SLOTS` | 32 | `src/fuse_passthrough.c:396` | 지문별 직전 상태 칸 |
| `ROOM_SCAN_BUFFER_SIZE` | 10 | `src/backend/api_server.py:333` | 등록용 스캔 버퍼 |
| `ROOM_SCAN_POLL_SEC` | 5 | `api_server.py:334` | 버퍼가 공유 메모리를 보는 간격 |
| `ROOM_POLL_MS` / `ROOM_POLL_LIMIT` | 5000 / 24 | `src/frontend/src/App.jsx:1719` | pending 재조회 간격·횟수 |
| `REFRESH_MIN_INTERVAL_SEC` | 3 | `fuse_passthrough.c:524` | Nautilus 새로고침 최소 간격 |
| (auto_run 검사) | 10초 | `src/external_app.py:972` | `_monitor_tick` 주기 |

### 부록 C. 소스 위치

| 단계 | 파일 | 주요 위치 |
|---|---|---|
| 감지 | `detector/wifi_detector.c` | `count_above_floor`:73, `set_bss_expiration`:89, `scan_wifi`:124, `send_wifi_context`:359, `main`:477 |
| 구조체 | `include/caafs_struct.h` | `Wifis[16]`:154, `wifi_updated_at`:167 |
| 집계 | `src/context_aggregator.c` | `shm_update_wifi`:262, `handle_event`:549 |
| K-of-N | `src/policy_eval.c` | `bssid_is_locally_administered`:274, `wifi_min_k`:319, `wifi_matches`:359 |
| 방 판정 연결 | `src/policy_eval.c` | `policy_set_room_judge`:451, `room_token_inside`:456, `network_token_present`:489 |
| 신선도·평가 | `src/policy_eval.c` | 임계 :630, 줄 평가 :814-849 |
| 방 계산(C) | `src/room_match.c`, `include/room_match.h` | `room_parse_token`:84, `room_scan_median`:158, `room_distance`:196, `room_next_inside`:229 |
| 방 상태(데몬) | `src/fuse_passthrough.c` | 이력·상태 :396-440, `daemon_room_judge`:443, `ctx_watch`:526, 등록 :1124 |
| 액션(데몬) | `src/fuse_passthrough.c` | `resolve_policy`:829, `caf_getattr`:1176, `caf_readdir`:1248, `caf_open`:1564, `caf_read`:1685 |
| 방 계산(파이썬) | `src/room_match.py` | `distance`:170, `next_inside`:187, `RoomJudge`:196, `build_fingerprint_token`:230 |
| 등록 API | `src/backend/api_server.py` | 스캔 버퍼 :349-377, `resolve_room_tokens`:476, `/api/room-capture`:870·:895, `/api/rooms`:908 |
| 미리보기 판정 | `src/backend/api_server.py` | `split_wifi_condition`:1414, `_network_condition_matches`:1530, `_wifi_condition_matches`:1545 |
| auto_run | `src/external_app.py` | `ROOM_JUDGE`:23, `_matches_wifi_condition`:723, room 판정 :790, `_monitor_tick`:865 |
| 웹 UI | `src/frontend/src/` | `wifiCondition.js`, `roomCondition.js`, `App.jsx` `WifiContextSelector`:1651·`RoomSelector`:1722 |

C 와 파이썬에 같은 계산이 따로 있다(`room_match.c` ↔ `room_match.py`, `wifi_matches` ↔
`_wifi_condition_matches`·`_matches_wifi_condition`·`wifiCondition.js`). 한쪽을 바꾸면 전부 맞춘다.

### 부록 D. 상위 N개 비교 전체 표

- 스크립트 `Claude/1007_2/wifi_topN_분석.py`, 원자료 `QA/.wifi_survey/_pasted_0930.txt`(연구실)·`QA/.wifi_survey/home/*.csv`(집).
  원자료에 BSSID 가 있어 커밋 금지
- 공통: 각 장소 1회차 제외, 하한 -80, 로컬 관리 MAC 제외, 판정 쪽 3회 중앙값, 지문 = 등록 자리 앞 3회
- N = 16 결과가 `plans/PLAN_wifi_장소판정_2026-09-30.md` 3-B 표(9.3 / -1.8)와 같아 현행 계산 재현을 확인했다
- 연구실: 등록 `inside`, 방 안 `inside`·`deep`, 방 밖 `door`. 집: 등록 `desk`, 방 안 `desk`·`corner`·`desk_body`, 방 밖 `door`·`next`·`living`

**지문만 상위 N**

| N | 연구실 등록자리 틈 | 연구실 방안전체 틈 | 집 등록자리 틈 | 집 방안전체 틈 |
|---|---|---|---|---|
| 3 | 3.8 | 1.1 | 6.7 | -2.5 |
| 4 | 5.3 | -0.8 | 8.1 | -2.7 |
| 5 | 5.1 | -1.2 | 8.9 | -2.8 |
| 6 | 5.1 | 2.0 | 9.3 | -1.8 |
| 8 | 6.6 | 1.0 | 9.3 | -1.8 |
| 10~16 | 8.3 | 0.7 | 9.3 | -1.8 |

**지문·현재 둘 다 상위 N**

| N | 연구실 등록자리 틈 | 연구실 방안전체 틈 | 집 등록자리 틈 | 집 방안전체 틈 |
|---|---|---|---|---|
| 3 | 23.0 | 7.3 | -7.2 | -13.9 |
| 4 | 13.2 | 4.6 | 1.2 | -9.9 |
| 5 | 7.6 | -1.0 | 3.2 | -6.2 |
| 6 | 8.9 | 0.6 | 5.5 | -3.2 |
| 8 | 5.8 | 2.1 | 9.0 | -2.1 |
| 10 | 8.2 | 0.5 | 9.3 | -1.8 |
| 12 | 8.1 | 0.5 | 9.3 | -1.8 |
| 16 | 8.3 | 0.7 | 9.3 | -1.8 |
