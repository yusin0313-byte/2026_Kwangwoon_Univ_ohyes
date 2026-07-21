# CAAFS — Context-Aware FUSE File System (프로젝트 개요)

> 이 문서는 **클로드(웹) 프로젝트 지식(Knowledge)** 에 넣어, 코드베이스 전체 맥락을
> 빠르게 이해시키기 위한 요약본입니다. 특정 파일을 수정하기 전에 이 문서로 큰 그림을
> 잡고, 세부 구현은 실제 소스를 확인하세요.
>
> - **프로젝트명**: 2026_Kwangwoon_Univ_ohyes (광운대 캡스톤/프로젝트)
> - **한 줄 요약**: 주변 **문맥(Context)** — 블루투스·와이파이·게이트웨이/VPN·연결 장치·실행
>   프로세스 — 을 실시간으로 수집하고, 그 문맥에 따라 **FUSE 파일시스템 위의 파일 접근을
>   동적으로 통제(숨김/차단/읽기전용/알림/자동실행)** 하는 시스템.
> - **주력 브랜치**: `integration/context-features` (여러 feature 브랜치의 통합 지점)
> - **대상 OS**: Linux (Ubuntu 계열). *개발자 로컬 환경은 Windows이나, 빌드·실행은 Linux/VM 기준.*

---

## 1. 핵심 아이디어 (What & Why)

일반 파일시스템은 "누가(권한)"만 보고 접근을 허용/거부합니다. CAAFS는 여기에 **"지금
어떤 상황인가(문맥)"** 를 더합니다.

예시 시나리오:
- **회사 와이파이에 연결되어 있고 + 특정 블루투스 사원증이 근처에 있을 때만** 기밀 폴더를 읽을 수 있다.
- **VPN(tun0)이 꺼져 있으면** 특정 파일을 자동으로 숨긴다.
- **업무 시간(예: 09~18시)에만** 문서를 열 수 있고, 그 외 시간엔 읽기전용/차단.
- 특정 파일이 열리면 **연동 프로그램을 자동 실행**하거나 **데스크톱 알림**을 띄운다.

이 "정책(Policy)"은 각 파일의 **확장 속성(xattr)** `user.cafs.policy` 에 문자열로 저장되고,
FUSE 데몬이 파일 접근 시점마다 **현재 문맥 + 정책**을 비교해 행동을 결정합니다.

---

## 2. 전체 아키텍처 (ASCII)

```
 ┌──────────────────────────────────────────────────────────────────────────┐
 │                         [ 감지기 계층 / Detectors (C) ]                     │
 │  bt_detector_dbus   wifi_detector   gateway_detector   dev_detector        │
 │  process_detector                                                          │
 │        │  각자 UNIX DGRAM 소켓으로 DGRAM_Event 전송                          │
 └────────┼─────────────────────────────────────────────────────────────────┘
          │  /tmp/aggregator_sock.sock   (SOCK_DGRAM, AF_UNIX)
          ▼
 ┌──────────────────────────────────────────────────────────────────────────┐
 │              [ 문맥 수집기 / context_aggregator (C) ]                       │
 │  · 모든 감지기의 이벤트 수신 → 하나의 Context 구조체로 통합                   │
 │  · 공유메모리(SHM "/caafs_context") + 세마포어("/caafs_sema")에 기록          │
 │  · ncurses로 현재 문맥을 터미널에 실시간 출력                                 │
 └────────┬───────────────────────────────────────────────┬─────────────────┘
          │ SHM (읽기전용 mmap)                             │ SHM
          ▼                                                ▼
 ┌───────────────────────────────┐        ┌──────────────────────────────────┐
 │  [ FUSE 데몬 / caafs_daemon ]  │        │  [ 백엔드 API / Flask ]           │
 │   fuse_passthrough.c          │        │   src/backend/api_server.py       │
 │  · 마운트: /tmp/fuse_mount     │        │  · SHM 읽어 문맥을 JSON으로 제공   │
 │  · 파일 접근마다               │        │  · xattr 정책 CRUD (파일 대상)     │
 │    evaluate_policy(xattr+문맥) │        │  · 서버 파일 브라우저              │
 │  · hide/deny/read_only 등 적용 │        │    :5000/api/*                    │
 │  · ActionEvent를 external_app  │        └───────────────┬──────────────────┘
 │    으로 전송(알림/자동실행)     │                        │ HTTP (CORS)
 └───────────────┬───────────────┘                        ▼
                 │ UNIX 소켓 (ActionEvent / DGRAM_External)  ┌─────────────────┐
                 ▼                                          │ [ 프론트엔드 ]   │
 ┌───────────────────────────────┐                         │ React + Vite     │
 │ [ 외부 실행기 / external_app ] │                         │ Tailwind         │
 │  src/external_app.py (tkinter) │                         │ :5173            │
 │  · 정책 트리거 시 알림/프로그램 │                         │ 문맥 대시보드 +   │
 │    자동 실행, 인메모리 레지스트리│                        │ 정책 설정 UI      │
 └───────────────────────────────┘                         └─────────────────┘

 ┌──────────────────────────────────────────────────────────────────────────┐
 │  [ 정책 설정 도구 ]                                                          │
 │   · Web UI (React)  ─ 백엔드 API 경유로 xattr 정책 주입/조회/삭제            │
 │   · CLI (policy-manager/Policy_CLI/cli_configurator.py, rich+InquirerPy)    │
 │      SHM에서 현재 문맥을 읽어 사용자가 고른 조건으로 xattr 직접 주입          │
 └──────────────────────────────────────────────────────────────────────────┘
```

---

## 3. 컴포넌트별 상세

### 3.1 감지기 (detector/*.c)
각 감지기는 독립 실행되는 C 프로그램으로, 주기적으로 문맥을 수집해
`DGRAM_Event`(태그드 유니온, `caafs_struct.h`)를 `/tmp/aggregator_sock.sock`으로 전송.

| 파일 | 역할 | 핵심 기술 |
|---|---|---|
| `bt_detector_dbus.c` | 주변/연결된 블루투스 장치(MAC·이름·RSSI) 감지 | GLib/GIO **D-Bus**(BlueZ) |
| `wifi_detector.c` | 주변 AP 스캔 + 현재 연결 와이파이(BSSID/SSID/신호) | `iw` 등 |
| `gateway_detector.c` | 게이트웨이 MAC, 서브넷, **VPN(tun0)** 존재 여부 | `if_nametoindex`, 라우팅 |
| `dev_detector.c` | 연결된 하드웨어 장치(USB 등) 목록 | **libudev** |
| `process_detector.c` | 실행 중 프로세스(pid·name·path), **배치 전송** | `/proc` 스캔 |

- 각 감지기는 `set_socket()` → 주기적 수집 → `sendto()` 패턴.
- 프로세스는 개수가 많아 `PROCESS_BATCH_SIZE(32)` 단위로 나눠 보냄
  (`ProcessContext.start_index/total_count/is_last`).

### 3.2 문맥 수집기 (src/context_aggregator.c → `context_aggregator`)
- 모든 감지기 이벤트를 수신해 하나의 `Context` 구조체로 병합.
- **공유메모리 `/caafs_context`** 에 mmap으로 기록, **세마포어 `/caafs_sema`** 로 동기화.
- ncurses로 BT/WiFi/장치/게이트웨이/연결정보/프로세스를 화면 섹션별로 출력
  (`LINE_*` 매크로가 출력 줄 위치).

### 3.3 FUSE 데몬 (src/fuse_passthrough.c → `caafs_daemon`)
- FUSE(libfuse3, `FUSE_USE_VERSION 31`) 기반 **패스스루 파일시스템**. 마운트 지점 `/tmp/fuse_mount`.
- 부팅 시 `shm_attach()`로 수집기의 공유메모리에 **읽기전용** 연결.
- 파일 접근 콜백(`readdir`, `getattr`, `open` 등)에서 **`evaluate_policy()`** 호출:
  1. 대상 파일의 xattr `user.cafs.policy`를 `lgetxattr`로 읽음
  2. 정책 라인을 파싱(`evaluate_policy_line`) → 현재 시각/문맥과 비교
  3. 매칭 시 행동 결정: `hide`, `DENY_ACCESS`(deny), `READ_ONLY_MODE`(read_only)
- 정책이 트리거되면 `ActionEvent`(`action_event.h`)를 소켓으로 보내 알림/프로그램 실행 유도.

### 3.4 외부 실행기 (src/external_app.py)
- tkinter GUI + UNIX 소켓 수신. `ContextRegistry`가 **디스크 I/O 없이 인메모리로** 정책 상태 관리.
- 정책 트리거(`ActionEvent`) 수신 시 데스크톱 알림 / 연동 프로그램 자동 실행,
  중복 실행 방지(`triggered`), 실행 프로세스 추적(`processes`).
- 소켓 경로는 C 헤더(`caafs_socket.h`)에서 정규식으로 동적 파싱 → **단일 진실원(SSOT) 유지**.

### 3.5 백엔드 API (src/backend/api_server.py, Flask :5000)
`create_app()`으로 앱 구성, 주요 엔드포인트(`/api` prefix):

| 라우트 | 메서드 | 역할 |
|---|---|---|
| `/api/context` | GET | SHM에서 현재 문맥 읽어 JSON 반환 (`get_current_context`) |
| `/api/files` | GET | 서버 파일 브라우저(루트 밖 접근 차단: `resolve_safe_browser_path`) |
| `/api/policies` | GET | 특정 대상의 xattr 정책 목록 조회 |
| `/api/policy` | POST | 정책 주입(파일 xattr에 `setxattr`) |
| `/api/policy` | DELETE | 정책 삭제 |

- `ctypes.Structure`로 C의 `Context`/`BTDevice`/`Wifi` 등을 **1:1 미러링**해 SHM을 직접 해석.
- 프로세스는 시스템/데몬성 항목을 `IGNORE_KEYWORDS`로 걸러 사용자 친화 목록만 노출.

### 3.6 프론트엔드 (src/frontend, React + Vite + Tailwind, :5173)
- `App.jsx` 단일 앱. `API_BASE_URL = http://localhost:5000/api`.
- **문맥 대시보드**(`ContextDashboard`): BT/WiFi/장치/프로세스 실시간 카드.
- **정책 설정 폼**(`PolicyForm`): 현재 문맥에서 조건(와이파이/BT/프로세스/시간)을 골라 정책 생성.
- **서버 파일 브라우저 모달**(`ServerFileBrowserModal`): 정책 적용 대상 파일 선택.

### 3.7 CLI 정책 설정기 (policy-manager/Policy_CLI/cli_configurator.py)
- `rich` + `InquirerPy` 대화형 TUI. SHM에서 현재 문맥을 읽어 조건 선택 후 xattr 직접 주입.
- 웹 UI를 쓸 수 없는 환경/디버깅용 대안 경로.

### 3.8 기타
- `caafs_refresh.py`: **Nautilus(파일 탐색기) 확장** — 소켓 신호를 받아 마운트 폴더 뷰 새로고침.
- `src/external_app.py`, 데몬은 `/tmp/*` 소켓으로 통신.

---

## 4. 정책(Policy) 데이터 포맷 — ⚠️ 버전 불일치 주의

정책은 파이프(`|`) 구분 문자열로 xattr `user.cafs.policy`에 저장됩니다. `X`는 "조건 없음".
**현재 코드베이스에 세 가지 필드 수가 공존**하므로 수정 시 반드시 정합성을 확인하세요.

- **CLI 설정기(cli_configurator.py, 11필드)**:
  ```
  rule_id | start | end | wifi | bt | gateway | subnet | tun | device | process_path | action
  ```
- **백엔드 파서(api_server.py, 6 또는 7필드)**:
  ```
  6: rule_id | start | end | wifi | bt | action
  7: rule_id | start | end | wifi | bt | process | action
  ```
- **FUSE 평가기(fuse_passthrough.c 주석 기준, 신·구 혼용)**:
  ```
  신: rule_id | start_t[,...] | end_t[,...] | wifi[,...] | bt[,...] | action | auto_close
  구: rule_id | start_t | end_t | action
  ```

> 👉 즉 **CLI가 쓰는 11필드 ↔ 백엔드/FUSE가 읽는 6~7필드**가 어긋나 있습니다.
> 정책 관련 작업 시 이 불일치 통일이 우선 과제일 가능성이 높습니다.

- **action 종류**: `hide`(목록에서 숨김) / `deny`→`DENY_ACCESS`(접근 차단) /
  `read_only`→`READ_ONLY_MODE`(읽기전용) / 알림·자동실행(ActionEvent: `ACT_NOTIFY/WARN/EXEC`).

---

## 5. 빌드 & 실행

### 5.1 의존성 (Ubuntu, `sulchi.sh` 참고)
```bash
sudo apt install iw libudev-dev libncurses-dev wmctrl
# + libfuse3-dev, libglib2.0-dev(gio-2.0), pkg-config
# Python: flask, flask_cors, posix_ipc  (src/requirements.txt)
# CLI:    rich, InquirerPy, posix_ipc
```
- FUSE 버전에 따라 루트 `Makefile`의 `PKG_MODULES`를 `fuse`↔`fuse3`로 조정.

### 5.2 빌드
```bash
make                 # → context_aggregator, caafs_daemon 생성
cd detector && make  # 감지기들 빌드
```

### 5.3 실행 순서 (개념)
1. `./context_aggregator`  (SHM/세마포어 생성, 반드시 **먼저**)
2. 각 감지기 실행 (`bt_detector`, `wifi_detector`, `gateway_detector`, `dev_detector`, `process_detector`)
3. `./caafs_daemon /tmp/fuse_mount`  (FUSE 마운트, SHM에 attach)
4. `python src/external_app.py`  (알림/자동실행)
5. `python src/backend/api_server.py`  (:5000)
6. `cd src/frontend && npm install && npm run dev`  (:5173)
- `test.sh`가 위 과정을 자동화(터미널 분할 실행 등). `make_clean.sh`로 언마운트/정리.

---

## 6. 저장소 구조 (요약)

```
├─ Makefile                     # context_aggregator + caafs_daemon 빌드
├─ include/                     # 공용 헤더 (구조체/소켓/SHM/액션 정의)
│   ├─ caafs_struct.h           #  ★핵심: Context, DGRAM_Event, 각종 구조체
│   ├─ caafs_socket.h           #  소켓 경로/상수
│   ├─ shm_context.h            #  SHM/세마포어 이름
│   ├─ context_aggregator.h     #  수집기용 상수
│   └─ action_event.h           #  ActionEvent / ActionType
├─ detector/                    # 감지기 5종 (+ Makefile)
├─ src/
│   ├─ context_aggregator.c     # 문맥 수집기(→ SHM, ncurses)
│   ├─ fuse_passthrough.c       # FUSE 데몬(정책 평가 엔진)
│   ├─ external_app.py          # 외부 실행기(tkinter, 알림/자동실행)
│   ├─ backend/api_server.py    # Flask API(:5000)
│   └─ frontend/                # React + Vite + Tailwind(:5173) 대시보드/정책 UI
├─ policy-manager/Policy_CLI/cli_configurator.py  # CLI 정책 설정기
├─ caafs_refresh.py             # Nautilus 확장(뷰 새로고침)
├─ test.sh / sulchi.sh / make_clean.sh            # 실행/설치/정리 스크립트
└─ GitConvention.md             # 브랜치·커밋 컨벤션(GitHub Flow, Conventional Commits)
```

---

## 7. 진행 상황 (git 히스토리 기반)

**완료/구현됨**
- 감지기 5종(BT/WiFi/게이트웨이/장치/프로세스) → 수집기 소켓 전송 파이프라인.
- 수집기 → SHM/세마포어 통합, ncurses 출력.
- FUSE 데몬의 SHM attach + xattr 정책 평가(hide/deny/read_only) + ActionEvent 송신.
- 연결된 Bт·와이파이 문맥 감지 및 전달 (`Merge connected Bluetooth and Wi-Fi context features`).
- 웹 정책 플로우: 다중 문맥/다중 시간대 정책, 편집 시 정책 보존, 서버 파일 브라우저,
  프로세스/게이트웨이/장치 문맥을 정책 UI에 연결.
- 통합 브랜치 `integration/context-features`로 다수 feature 브랜치 병합.

**미완/주의 (추정)**
- **정책 포맷 필드 수 불일치**(11 vs 6~7) 통일 필요 — 4장 참고.
- 일부 커밋 메시지가 "전송 아직" 등 미완 상태를 시사(연결 BT 감지 후 전송 로직 등).
- 원격 feature 브랜치 다수(`feat/route_detector`, `feat/dev_detector`, `feat/connected_btNwifi` 등)
  존재 → 통합/정리 진행 중.

---

## 8. 협업/작업 규칙 (요약)

- **Git**: GitHub Flow. 브랜치 `feature/…`, 커밋은 Conventional Commits(`feat/fix/docs/...`).
  (`GitConvention.md` 참조). 작업 사이클: 시작 전 `git pull`, 끝나면 `add→commit→push`.
- **문서화**: 프로젝트 코드 수정 시 관련 문서 업데이트 권장.
- **환경 주의**: 개발자 로컬은 Windows이나, 이 프로젝트의 빌드·실행은 **Linux/VM 전제**.
  (FUSE, libudev, D-Bus, POSIX SHM/세마포어 모두 Linux 기능)

---

## 9. 자주 헷갈리는 포인트 (클로드 참고용)

- **SHM/세마포어 이름**: `/caafs_context`, `/caafs_sema` (수집기가 생성, 나머지는 attach).
- **소켓 경로**: 수집기 수신 `/tmp/aggregator_sock.sock`, 외부실행기 `/tmp/caafs_ext_sock`,
  액션 `caafs_action.sock`. Python 측은 헤더에서 경로를 파싱하므로 **헤더가 SSOT**.
- **마운트 지점**: 코드에 `/tmp/fuse_mount`와 `/tmp/fuse_root`가 혼재 → 확인 필요.
- **xattr 키**: `user.cafs.policy` (C·Python·CLI 모두 동일).
- `Context`(SHM용, 요약 문맥)와 `DGRAM_Event`(소켓 전송용, 태그드 유니온)는 **다른 구조체**.

<!-- 이 문서는 CAAFS 코드베이스 스냅샷 기준으로 작성됨. 코드 변경 시 함께 갱신 요망. -->
