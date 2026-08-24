# CLAUDE.md

이 파일은 Claude Code(claude.ai/code)가 이 저장소에서 작업할 때 참고할 가이드를 제공한다.

## Claude 작업 규칙 (필독)

이 저장소에서 작업할 때는 아래 규칙을 반드시 지킨다.

1. **답변은 한국어로.** 코드 식별자, 명령어, 기술 용어(예: FUSE, xattr, semaphore)는 원문 그대로 사용해도 됨.
2. **프로젝트 실행 명령은 직접 실행하지 않는다.** `make`, `npm run ...`, `python3 ...`, `./sulchi.sh`,
   `Test2.sh`, `Detector_test.sh` 등 빌드/실행/테스트에 해당하는 명령은 제안만 하고 사용자가 직접 실행한다.
   파일 백업 등 보조 작업(`mkdir`, `cp`)에 한해 Bash 사용 가능.
3. **git/GitHub 관련 명령어는 일체 사용하지 않는다.** `git status`/`diff`/`log`/`commit`/`push` 등 모두 금지.
   변경 이력 확인이 필요하면 파일 diff를 직접 비교하거나 사용자에게 요청한다.
4. **기존 파일을 수정하기 전에는 원본을 백업한다.** 세션 내 첫 백업 시점에 `./Claude/<월일>_<순번>/` 폴더를
   만들고 (예: `./Claude/0802_1/`, 같은 날 새 세션이면 `_2`, `_3`...로 증가), 원본 경로 구조를 유지해
   원본을 복사해 둔 뒤 실제 파일을 수정한다. 새로 만드는 파일에는 적용하지 않는다.
5. **작성하는 코드에는 이해를 돕는 주석을 단다.** (이 프로젝트에서는 기본적인 "주석 최소화" 방침보다 우선함)
6. **파괴적이거나 되돌리기 어려운 작업은 실행 전 반드시 확인받는다.** (예: 대량 삭제, 파일 덮어쓰기 등)
7. **요청 범위를 벗어난 리팩토링·기능 추가·스타일 변경은 하지 않는다.**
8. **규모가 있는 작업은 시작 전에 계획을 설명하고 승인을 받은 뒤 진행한다.**
9. **민감정보(비밀번호, WiFi 자격증명, API 키 등)를 코드/로그/문서에 남기지 않는다.**
10. **작업 범위는 이 프로젝트 루트 디렉토리 내부로 한정한다.** 프로젝트 외부의 파일/폴더는 건드리지 않는다
    (백업 폴더 `./Claude/`는 프로젝트 루트 내부이므로 예외 아님, 정상 허용).
11. **응답에 미사여구를 붙이지 않는다.** 짧고 직접적으로 답한다.
12. **작업을 하나 끝낼 때마다 세션 로그 파일에 기록한다.** 위치는 규칙 4와 동일한 세션 폴더
    `./Claude/<월일>_<순번>/작업로그.md` (해당 세션에서 아직 폴더가 없으면 새로 만듦). `date` 명령으로
    실제 시각을 확인해 `### HH:MM:SS` 제목 아래 작업 내용과 변경/생성한 파일을 bullet로 적는다.
13. **프로젝트 코드(C/Python/JS 등 소스 코드) 수정은 매 수정마다 확인받는다.** 파일 하나를 통째로
    고치기 전에 무엇을 어떻게 바꿀지 먼저 보여주고 승인받은 뒤 적용한다. 여러 파일을 고쳐야 하면
    한 파일씩 순서대로 확인받는다. `.sh` 스크립트 수정이나 문서(`*.md` 등) 작성은 이 규칙에서 제외 —
    기존 규칙(6, 8번)대로 처리.

## 프로젝트 개요

CAAFS(Context-Aware Fuse File System)는 사용자의 실시간 문맥(연결된 WiFi/블루투스, 활성 게이트웨이,
실행 중인 프로세스, 연결된 USB/블록 장치, 시간대)에 따라 FUSE로 마운트된 디렉토리 안의 파일을
숨기거나(hide) 차단하거나(deny) 읽기 전용(read-only)으로 제한하는 리눅스 시스템이다. 정책은 파일별로
리눅스 xattr에 저장되며, FUSE 데몬이 디렉토리 조회/열기/쓰기 시마다 이를 평가한다.

소스 코드 주석과 커밋 메시지 대부분이 한국어로 작성되어 있다. 광운대학교 팀 프로젝트다
(README: `2026_Kwangwoon_Univ_ohyes`).

## 빌드

전체를 한 번에 빌드하는 최상위 빌드 시스템은 없다 — 컴포넌트별로 따로 빌드해야 한다.

```bash
# 핵심 데몬(context_aggregator, caafs_daemon), 저장소 루트에서 실행
make            # context_aggregator, caafs_daemon 둘 다 빌드
make clean

# 감지기(wifi/bt/gateway/device/process), 저장소 루트에서 실행
make -C detector
make -C detector clean

# 전체 빌드 확인만 수행(데몬, 감지기, 백엔드 문법, 프론트엔드)
./sulchi.sh check

# 백엔드(Python, 빌드 단계 없음) — 문법 검사만
python3 -m py_compile src/backend/api_server.py

# 프론트엔드(React + Vite)
cd src/frontend && npm install && npm run build
```

빌드 의존성: `gio-2.0`, `fuse3`(libfuse3 대신 libfuse2가 설치된 경우 `Makefile` 상단 주석을 참고해
`fuse`로 변경), `libudev`, `ncurses`. libfuse 3.16.2를 소스에서 빌드하는 방법은 `libfuse_설치.txt`,
apt 패키지 목록은 `sulchi.sh`를 참고. Python 의존성은 `requirements.txt`(루트)와
`src/requirements.txt`(백엔드/CLI가 공유 메모리를 읽는 데 필요한 `posix-ipc` 추가)로 나뉘어 있다.

자동화된 테스트는 없다(테스트 프레임워크나 CI가 구성되어 있지 않음). `Detector_test.sh` / `Test2.sh`는
대화형으로 수동 실행하는 스크립트로(WiFi 자격증명 입력을 요구하고, 컴포넌트마다 gnome-terminal 창을
띄우며, 실제 WiFi 동글이 필요함) — 비대화형으로 실행을 시도하지 말 것.

## 전체 스택 실행

`sulchi.sh run`은 전체를 빌드한 뒤 각 컴포넌트를 별도 터미널(gnome-terminal 또는
x-terminal-emulator)로 실행한다. 순서는 `context_aggregator` → `caafs_daemon`(FUSE 마운트, sudo 필요)
→ `src/backend/api_server.py` → 프론트엔드 dev 서버 → 감지기들이다. `/etc/fuse.conf`에
`user_allow_other`가 있어야 한다. 환경변수: `CAAFS_MOUNT_DIR`(기본값 `/tmp/fuse_mount`),
`PORT`(API, 기본값 5000), `FRONTEND_PORT`(기본값 5173).

`Test2.sh`는 같은 실행 순서의 더 오래되고 하드웨어에 더 종속적인 버전이다 — 추가로 데모용 WiFi
동글을 가짜 게이트웨이로 설정하고(인터페이스명 `wlx90de803214ba`가 하드코딩됨), 트래픽을 그쪽으로
강제하기 위해 기본 NIC(`ens33`)를 비활성화하며, `wmctrl`로 창을 배치한다. 실행 전에 동글 인터페이스명을
로컬 환경에 맞게 수정해야 한다.

`make_clean.sh`는 FUSE 마운트를 해제하고 빌드 산출물을 정리한다(현재 이 체크아웃에는 존재하지 않는
`external_module/` 디렉토리도 대상에 포함되어 있는데, 이 단계는 실패해도 무해하게 넘어감).

수동 실행 순서가 중요하다: `context_aggregator`가 공유 메모리 세그먼트를 먼저 생성해야
`caafs_daemon`이나 감지기들이 거기에 붙을(attach) 수 있고, Process Detector가 데이터를 보내기 전에
반드시 떠 있어야 한다(그렇지 않으면 `sendto`가 `ENOENT`를 반환함).

## 아키텍처

### 컴포넌트 구성

- **`src/context_aggregator.c`** → 바이너리 `context_aggregator`. 중앙에서 단독으로 쓰기를 담당하는
  프로세스. `Context` 구조체 크기의 POSIX 공유 메모리 세그먼트(`/caafs_context`, 이름 있는 세마포어
  `/caafs_sema`로 보호됨)와 `curses` 기반 상태 TUI를 생성한다. Unix `SOCK_DGRAM` 소켓
  (`/tmp/aggregator_sock.sock`)을 `epoll`로 감시하며 각 감지기로부터 `DGRAM_Event` 메시지를 받아
  세마포어로 보호된 상태에서 공유 메모리의 해당 필드에 반영한다.
- **`detector/*.c`** → `bt_detector_dbus`, `wifi_detector`, `gateway_detector`, `dev_detector`,
  `process_detector`. 각각 독립적으로 동작하며 신호 소스 하나씩을 폴링한다(D-Bus를 통한 BlueZ,
  `wpa_cli`, 기본 라우트/VPN 인터페이스, `libudev`, `/proc`). 결과를 `DetectorType`으로 태그된
  `DGRAM_Event`로 만들어 aggregator 소켓에 `sendto()`한다. `process_detector`는 의도적으로 권한 없이
  실행된다 — `/proc/PID/exe`를 읽기 때문에 현재 사용자가 소유한 프로세스만 볼 수 있으며, root 데몬을
  보려면 sudo로 실행하도록 바꿔야 한다.
- **`src/fuse_passthrough.c`** → 바이너리 `caafs_daemon`. 실제 백업 디렉토리(`rootdir = "/tmp/fuse_root"`,
  하드코딩됨) 위에 마운트되는 FUSE3 passthrough 파일시스템. aggregator가 소유한 공유 메모리 세그먼트에
  읽기 전용으로 붙는다. `readdir`/`open`/`write`가 호출될 때마다 대상 파일의 `user.cafs.policy` xattr을
  읽어 현재 공유 메모리 문맥과 대조 평가하고, 다음 중 하나를 반환한다: 허용(0), 목록에서 숨김(1),
  접근 거부(`-EACCES`, 2), 읽기 전용 강제(3, `O_RDONLY`가 아닌 열기/쓰기를 차단). 거부되거나 읽기 전용
  제한에 걸린 접근은 Unix 데이터그램 소켓(`EXT_SOCK_PATH`, `/tmp/caafs_ext_sock`)을 통해
  `src/external_app.py`로도 전달되어 데스크톱 팝업을 띄우며, 공유 메모리 문맥이 바뀔 때마다
  `/tmp/caafs.sock`으로 `"r"` 데이터그램을 보내 `caafs_refresh.py`(Nautilus 확장)가 파일 관리자 창을
  자동 새로고침하게 만든다.
- **`src/backend/api_server.py`** → Flask API(`CAAFS_FILE_ROOT` 환경변수로 탐색 가능한 루트를 지정,
  기본값 `/tmp/fuse_mount`). 같은 공유 메모리 `Context` 구조체를 `ctypes`로 재구현해 실시간 문맥을
  읽고(`GET /api/context`), 마운트된 디렉토리를 탐색하며(`GET /api/files`, `CAAFS_FILE_ROOT`를 벗어나는
  경로 순회를 방지), 백업 파일의 `user.cafs.policy` xattr을 직접 읽고 쓴다
  (`GET/POST/DELETE /api/policy`, `GET /api/policies`).
- **`src/frontend/`** → React 18 + Vite + Tailwind 대시보드(`App.jsx`가 사실상 앱 전체). Flask API와
  통신해 실시간 문맥을 보여주고 정책을 관리한다.
- **`policy-manager/Policy_CLI/cli_configurator.py`** → 독립 실행되는 터미널(rich/InquirerPy) 정책
  편집기. `Context` 구조체를 자체적으로, 더 오래된 `ctypes` 버전으로 미러링하고 있다 — **현재
  `connected_bt` 필드가 빠져 있고 `process`/`connected_Wifi` 순서도
  `caafs_struct.h`/`api_server.py`와 다르다**는 점에 주의. 구조체 레이아웃의 또 다른 근거로 삼지 말고
  구식/미동기화된 클라이언트로 취급할 것.
- **`caafs_refresh.py`** → GNOME 파일(Nautilus) 파이썬 확장. `/tmp/caafs.sock`을 감시하다가 FUSE
  데몬으로부터 알림을 받으면 마운트 URI 하위에서 열려 있는 창에 `reload` 액션을 발생시킨다.

### 공유 계약(C와 Python 양쪽에서 동기화 상태를 유지해야 함)

- **`include/caafs_struct.h`**가 공유 메모리에서 쓰이는 바이너리 `Context` 레이아웃의 단일 진실
  공급원(single source of truth)이다. `src/backend/api_server.py`가 `ctypes.Structure`로 필드
  하나하나를 그대로 미러링하고 있으므로, 한쪽을 바꾸면 다른 쪽도 같이 바꿔야 한다 — 그렇지 않으면
  읽기 결과가 소리 없이 어긋난다(필드가 밀리면서 바뀐 필드 이후 모든 값이 쓰레기 값이 됨). 같은
  헤더에 있는 `DGRAM_Event`는 감지기 → aggregator 소켓 메시지의 와이어 포맷이며 `DetectorType` enum으로
  태그된다.
- **`include/caafs_socket.h`**는 aggregator와 모든 감지기가 공유하는 Unix 소켓 경로(`AGGREGATOR_SOCKET`)와
  FUSE 데몬의 외부 팝업용 소켓(`EXT_SOCK_PATH`)을 정의한다.
- **`include/shm_context.h`**는 `SHM_NAME`/`SEM_NAME`을 정의하며, aggregator(writer),
  `caafs_daemon`(reader), `api_server.py`(reader), `cli_configurator.py`(reader)가 동일하게 사용한다.
- **`include/action_event.h`**는 `ActionEvent`/`ActionType`을 정의하며, 현재는 C 쪽에서만 사용된다.

### 정책 포맷 (`user.cafs.policy` xattr)

파이프(`|`)로 구분되며, 개별 백업 파일에 줄바꿈으로 구분된 규칙 한 줄씩 설정된다:

```
rule_id|start_hour[,start...]|end_hour[,end...]|wifi_bssid[,...]|bt_mac[,...]|[process_path[,...]|]action[|auto_close]
```

- 필드 6개 = 프로세스 조건 없음(`process`는 `X`로 간주); 필드 7개 = 프로세스 조건 포함; 8번째 필드
  (`true`/`false`)는 `auto_close`이며 `action=auto_run`일 때만 의미가 있다(FUSE 데몬이 아니라
  `external_app.py`의 `ContextRegistry`가 해석함).
- 어느 조건 필드든 `X`(또는 빈 값)이면 "제약 없음" / 항상 매칭됨을 뜻한다.
- 시간 범위는 넘어갈 수 있다: `start > end`이면 `hour >= start || hour <= end`로 매칭한다(밤을 넘기는
  범위).
- `action`은 부분 문자열로 매칭된다(`hide`, `deny`, `read_only`, `auto_run`) — C
  (`fuse_passthrough.c`의 `evaluate_policy_line`)와 Python(`api_server.py`의 `parse_policy_string`)
  양쪽이 이 포맷을 각자 독립적으로 파싱하므로, 포맷을 바꾸면 둘 다 호환되게 맞춰야 한다.
- 예전 4필드(`rule_id|start|end|action`) 포맷도 하위 호환을 위해 FUSE 데몬의 파서와
  `external_app.py`에서 여전히 인식된다.

### IPC 요약

| 채널 | 종류 | 방향 |
|---|---|---|
| `/caafs_context` + `/caafs_sema` | POSIX 공유 메모리 + 이름 있는 세마포어 | aggregator가 씀 → daemon/api_server/CLI가 읽음 |
| `/tmp/aggregator_sock.sock` | Unix `SOCK_DGRAM` | 감지기들 → aggregator |
| `/tmp/caafs_ext_sock` | Unix `SOCK_DGRAM` | `caafs_daemon` → `external_app.py` (거부/읽기전용 팝업) |
| `/tmp/caafs.sock` | Unix `SOCK_DGRAM` | `caafs_daemon` → `caafs_refresh.py` (문맥 변경 시 Nautilus 자동 새로고침) |
| `user.cafs.policy` xattr | 백업 파일의 파일시스템 xattr | `api_server.py`/CLI가 씀, `caafs_daemon`과 `external_app.py`가 읽음 |

### 로그

`sulchi.sh`로 실행하면 컴포넌트별 런타임 로그가 `log/*.log`에 남는다(`aggregator`, `api_server`,
`bt_detector_dbus`, `dev_detector`, `frontend`, `fuse`, `gateway_detector`, `wifi_detector`).
`caafs_daemon`은 추가로 `fuse_passthrough.c`의 `write_log()`/`log_result()`를 통해 작업 디렉토리의
`fuse_log.txt`에 시스템 콜 단위의 구조화된 로그를 남긴다.
