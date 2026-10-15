# CLAUDE.md

이 파일은 Claude Code(claude.ai/code)가 이 저장소에서 작업할 때 참고할 가이드를 제공한다.

## Claude 작업 규칙 (필독)

이 저장소에서 작업할 때는 아래 규칙을 반드시 지킨다.

1. **답변은 한국어로.** 코드 식별자, 명령어, 기술 용어(예: FUSE, xattr, semaphore)는 원문 그대로 사용해도 됨.
2. **프로젝트 실행 명령은 직접 실행하지 않는다.** `make`, `npm run ...`, `python3 ...`, `SETUP.sh`,
   `CHECK.sh`, `test.sh`, `Run_All.sh`, `Detector_test.sh` 등 빌드/설치/실행/테스트에 해당하는
   명령은 제안만 하고 사용자가 직접 실행한다.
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
14. **문서를 일기처럼 쓰지 않는다.** 문서에는 **현재 사실**만 적는다. 무엇이 바뀌었는지는
    **해당 항목에 한 줄**로 표시하되, 그 한 줄에 **언제 확인했고 / 지금 어떻게 되어 있고 /
    그래서 어떻게 하면 되는지** 셋을 담는다.

    - 좋음: `(2026-08-24 확인 — caf_read 에 정책 검사 있음. 어서션만 붙이면 된다)`
    - 나쁨(너무 짧음): `(2026-08-24 정정)`
    - 나쁨(일기): `소스를 확인해 보니 정책 검사가 있었다. 어서션이 없어서 3주 동안 …`

    경위·발견 과정·반성 같은 서술은 **`./Claude/<세션>/작업로그.md`** 에 쓰고,
    **거기서도 짧게 핵심만** 적는다 — 한 작업당 몇 줄이면 된다.

    **경위를 짧게나마 적어도 되는 곳은 아래 셋뿐이다**(2026-09-13 확정).
    허용이지 권장이 아니다 — 여기서도 간결해야 한다.

    | 곳 | 왜 |
    |---|---|
    | `트러블슈팅/` | 원인 분석이 문서의 본문이다 |
    | `plans/` | 그 시점의 계획·판단 기록이다 |
    | 변경 이력 표 | 이력을 남기라고 만든 자리다. 위 한 줄 형식으로 |

    그 밖의 모든 문서(정본 명세·검토·QA·README)에는 **현재 사실만** 쓴다.

## 프로젝트 개요

CAAFS(Context-Aware Fuse File System)는 사용자의 실시간 문맥(연결된 WiFi/블루투스, 활성 게이트웨이,
실행 중인 프로세스, 연결된 USB/블록 장치, 시간대)에 따라 FUSE로 마운트된 디렉토리 안의 파일을
숨기거나(hide) 차단하거나(deny) 읽기 전용(read-only)으로 제한하는 리눅스 시스템이다. 정책은 파일별로
리눅스 xattr에 저장되며, FUSE 데몬이 디렉토리 조회/열기/쓰기 시마다 이를 평가한다.

소스 코드 주석과 커밋 메시지 대부분이 한국어로 작성되어 있다. 광운대학교 팀 프로젝트다
(README: `2026_Kwangwoon_Univ_ohyes`).

## 환경 세팅 (신규 PC/VM에서 1회)

```bash
bash SETUP.sh    # Ubuntu 22.04 기준 apt/pip/npm 의존성 설치 + fuse.conf 설정 + 최초 빌드
bash CHECK.sh    # 데모 직전 장치·환경 점검 (읽기 전용, 시스템 상태 변경 없음)
```

`SETUP.sh`는 `build-essential`, `pkg-config`, `libglib2.0-dev`, `libfuse3-dev`, `fuse3`,
`libudev-dev`, `libncurses-dev`, `wmctrl`, `python3-tk`, `python3-nautilus`, `attr`,
`python3-uno`, `fio` 등을 설치하고 Node 22 확인, `/etc/fuse.conf`의 `user_allow_other` 추가,
Nautilus 확장 배치까지 한다. `soffice` 는 자동 설치하지 않고 없으면 경고만 한다(수백 MB).
(2026-09-08 추가 — `python3-uno` 는 2026-08-25 의 `.pptx`/`.docx` `auto_close` 에 필수인데
빠져 있었다. `fio` 는 `mem/` 측정용. 신규 PC 라면 `bash SETUP.sh` 를 다시 돌리면 된다.)
`CHECK.sh`는 빌드 산출물·필수 명령·`pkg-config` 모듈·FUSE·무선·BT·IPC 잔존물·포트·xattr 지원
여부를 점검하고 PASS/WARN/FAIL로 요약한다. 2a 절에서 `soffice`/`python3-uno` 도 본다
(2026-09-08 추가 — 없으면 `.pptx`/`.docx` `auto_close` 만 못 쓰므로 FAIL 이 아니라 WARN 이다). 동글과 유선 인터페이스명은 `CAAFS_DONGLE` /
`CAAFS_WIRED_IF` 환경변수로 덮어쓸 수 있다.

## 빌드

전체를 한 번에 빌드하는 최상위 빌드 시스템은 없다 — 컴포넌트별로 따로 빌드해야 한다.

```bash
# 핵심 데몬(context_aggregator, caafs_daemon), 저장소 루트에서 실행
make            # context_aggregator, caafs_daemon 둘 다 빌드
make clean

# 감지기(wifi/bt/gateway/device/process), 저장소 루트에서 실행
make -C detector
make -C detector clean

# 전체 빌드 + 자동 테스트 확인(데몬, 감지기, C/Python 테스트, 프론트엔드)
./test.sh check

# 백엔드(Python, 빌드 단계 없음) — 문법 검사만
python3 -m py_compile src/backend/api_server.py

# 프론트엔드(React + Vite)
cd src/frontend && npm install && npm run build
```

빌드 의존성: `gio-2.0`, `fuse3`(libfuse3 대신 libfuse2가 설치된 경우 `Makefile` 상단 주석을 참고해
`fuse`로 변경), `libudev`, `ncurses`. libfuse 3.16.2를 소스에서 빌드하는 방법은 `libfuse_설치.txt`,
apt 패키지 목록은 `SETUP.sh:24-26`과 `Doc/claude/의존성_패키지_목록.md`를 참고.
Python 의존성은 루트 `requirements.txt` 하나로 관리된다(`src/requirements.txt`는 존재하지 않음).

## 테스트

자동 테스트가 존재한다(CI는 없음). 루트 `Makefile`에 타겟이 정의되어 있다.

```bash
make test          # test-c + test-python 전부
make test-c        # tests/c 의 C 테스트 (make -C tests/c test)
make test-python   # python3 -m unittest discover -s tests -p 'test_*.py' -v
./test.sh check    # 빌드 + 위 자동 테스트 + 프론트엔드 빌드까지 한 번에
```

- `tests/test_api_server.py` — 정책 직렬화, 파일 탐색, 정책 CRUD, 적용 정책 미리보기, 컨텍스트 API
- `tests/test_external_app.py` — `auto_run` 등록/갱신, 문맥 매칭, `auto_close`, 컨텍스트 API 오류 처리
- `tests/c/test_fuse_policy.c` — `policy_eval_line()`의 정책 문자열·문맥 판정
- `tests/c/test_fuse_integration.c` — 실제 xattr 기반 폴더 상속과 변경 콜백 차단 로직
- `tests/c/test_policy_edge.c` — 정책 파서·판정의 **경계값과 실패 모드**(D9·D10·D11·E6·F-12)와
  낡음 마스크(`E26-0~7` — 축 독립성·임계 경계·`0`·미래·`NULL`).
  알려진 결함은 KNOWN-FAIL 로 세고 넘어간다 — **고쳐지면 `* FIXED` 로 알려준다**
- `tests/c/test_detectors.c` — 하드웨어 없이 검증 가능한 detector 순수 로직

하드웨어·GUI 가 필요한 확인은 `QA/수동_체크리스트.md`(정본)와 `QA/autorun/` 에 있다.
(2026-08-23: 중복이던 `tests/manual/` 을 폐기하고 위 둘로 흡수했다.)
`Detector_test.sh` / `Run_All.sh`는 대화형으로 수동 실행하는 스크립트로(WiFi 자격증명 입력을 요구하고,
컴포넌트마다 gnome-terminal 창을 띄우며, 실제 WiFi 동글이 필요함) — 비대화형으로 실행을 시도하지 말 것.

### 메모리 사용량 측정 (`mem/`)

`mem/mem.sh` 가 수집기다(2026-09-08 추가). `bash mem/mem.sh s1` 처럼 서브커맨드로 부르면
대상 프로세스의 `Pss`/`SwapPss` 를 `mem/out/*.csv` 에 쌓고 `report` 로 요약한다.
장치 많은 곳으로 이동·USB 핫플러그·Nautilus 창 확인 같은 **사람이 하는 조작은 자동화하지
않는다** — 사람이 상태를 만들고 서브커맨드를 부르는 방식이다. 진행 순서는 `mem/README.md`,
지표 선택과 판정 기준의 근거는 `plans/PLAN_메모리사용량측정_2026-09-08.md`.

측정 결과는 **`mem/최종_메모리사용량.md` 가 정본**이다(2026-09-11 작성 — 상주 123 MB,
그중 `soffice` 63 % / 파이썬 34 % / C 컴포넌트 전부 4 MB. 예상 질문 대응까지 들어 있다).
회차별 원자료 해석은 `mem/결과분석_0910_2141.md`(S1/S2 3회),
`mem/결과분석_0910_2328.md`(S3 6시간), `mem/결과분석_0911_보조측정.md`(빈 Flask·Nautilus 확장·
`import uno`)를 본다. 보조 측정은 `mem/probe_uno.sh` / `mem/probe_nautilus.sh` 가 따로 있다
(2026-09-11 추가 — `mem.sh` 서브커맨드가 아니라 별도 파일이다).
S3 에서 `bt_detector_dbus.c:343` 의 GVariant 포맷 누수(시간당 60 kB)를 찾아 `&o` 로 고쳤다 —
**수정 후 6시간 재측정은 아직 안 했다**. 경위는 `트러블슈팅/2026-09-11_bt_detector_메모리누수.md`.

측정 시 주의: **`./test.sh stop` 은 `soffice` 를 정리하지 않는다**(정리 목록에 없음).
`external_app` 이 띄운 UNO 리스너가 남아 `MemAvailable` 비교를 오염시키므로
`mem.sh reset` 이 직접 죽인다. **복귀 확인용 `s1` 은 `./test.sh run` 으로 스택을 다시 띄운 뒤에
불러야 한다** — 내린 채 부르면 대상이 0~1개로 잡혀 빈 결과가 나온다.

### QA 체계 (`QA/`)

`tests/` 와 `QA/` 는 **"무엇이 필요한가"** 로 나뉜다 — 단위/통합이 아니다.
`tests/` = 빌드나 파일시스템만 있으면 되는 것(L0~L1),
`QA/` = 마운트·GUI·하드웨어가 필요한 것(L2~L4).
그래서 `test_fuse_integration.c` 처럼 실제 xattr 을 쓰는 것도 `tests/` 에 있다 —
마운트가 필요 없기 때문이다. `QA/run_qa.sh` 가 내부에서 `make test` 를 호출한다.

검사 파일 머리 주석에는 `QA-LEVEL:` / `QA-WHAT:` / `QA-NEEDS:` / `QA-RUN:` 을 적어 둔다.
**그 파일이 무엇이고 언제 돌리는지 파일 자신이 답하게** 하기 위한 것이다 —
목록을 문서에 적으면 파일이 늘 때마다 낡기 때문이다.

```bash
make qa            # 빌드 + 단위 테스트 + e2e 시나리오 → QA/.last_report.md
make qa-e2e        # e2e 만
make qa-list       # 테스트 대상 커버리지 요약
make qa-manual     # 수동 QA 진행 도우미(대화형) → QA/.last_manual_report.md
make qa-autorun    # auto_run/auto_close 15조건(X11 필요) → QA/.last_autorun.md
bash QA/e2e/02_wifi_deny_hide.sh --only 3    # 케이스 하나만 재현
bash QA/manual_qa.sh --from 5                # 수동 QA 를 §5 부터
bash QA/autorun/run.sh --only 1              # auto_run/auto_close 조합 테스트(X11 필요)
```

| 파일 | 역할 |
|---|---|
| `QA/테스트_매트릭스.md` | 모듈·기능 135개 항목 전수 목록. **기능을 추가하면 여기에 항목을 추가한다** |
| `QA/수동_체크리스트.md` | 하드웨어·GUI 등 사람이 직접 봐야 하는 것 (정본) |
| `QA/manual_qa.sh` | 위 체크리스트를 대화형으로 진행. 자동 가능한 건 스크립트가 하고 사람은 `p/f/h/s` 판정만 |
| `QA/tools/fake_context.py` | 공유 메모리에 가짜 문맥 주입 — **WiFi 동글·USB 없이 문맥 조건을 검증**한다. **값과 신선도는 독립이다** — 값을 안 줘도 갱신시각은 찍히고(감지기는 "0개" 를 보고한다), 감지기 정지는 `--stale <축>` 으로 명시할 때만 만들어진다. `--show` 가 축별 신선도를 같이 보여준다 (2026-09-20 변경). `--wifi` 항목마다 `BSSID=dBm` 으로 AP 별 세기를 줄 수 있다(2026-10-01 추가 — 방 조건 e2e 용) |
| `QA/tools/fake_wpa_cli.sh` | PATH 를 가로채 **WiFi 스캔 실패를 주입**한다 — `wifi_detector` 재시도(`C2-1`) 확인용. `sudo env "PATH=..."` 로 띄워야 먹는다 (2026-09-20 추가) |
| `QA/tools/qa_lib.sh` | e2e 공통 함수(마운트·assert·집계) |
| `QA/tools/stale_read_probe.py` | 열어 둔 fd 를 잡은 채 **페이지 캐시를 버리며** 읽는다 — 안 버리면 `caf_read` 가 호출되지 않아 낡아도 계속 읽힌다(`E27`). `08_stale_read` 가 쓴다 (2026-09-22 추가) |
| `QA/tools/hold_sema.py` | 세마포어 `/caafs_sema` 를 **잡고 버티거나(`hold <초>`) 잡은 채 죽는다(`die`)** — 대기 상한(`E30`) 손 확인용. `die` 뒤에는 `./test.sh stop` 이나 수집기·데몬 재시작으로만 풀린다 (2026-09-23 추가) |
| `QA/tools/wifi_survey.sh` | 방 안·복도·옆방에서 `wpa_cli` 스캔 → **WiFi 상위 W개 겹침으로 방 안팎이 갈리는지** 판정(`scan <장소>` / `report [W]` / `fingerprint <방안 지점...>` 세기 지문). 2026-09-23 측정 — 겹침 방식은 문 앞에서 불안정, 세기 지문(방 안 두 곳 등록)은 방 안 거리 4~11 / 문 앞 17~19 로 갈림. 설계안 `plans/PLAN_wifi_세기지문_방구분_2026-09-23.md`(착수 미정), 결과 `QA/.wifi_survey/*.csv` 는 BSSID 가 남으니 커밋 금지 (2026-09-23 추가) |
| `QA/autorun/` | `auto_run`/`auto_close` 를 **USB 없이** 15가지 조건으로 검증 → `QA/.last_autorun.md` |
| `QA/e2e/01~10_*.sh` | 시나리오별 자동 검증. `08` 은 **열어 둔 fd** 가 문맥이 낡으면 막히는지 본다(`E26`). `09` 는 세마포어가 갇혀도 데몬·API 가 안 멈추는지 본다(`E30`, 2026-09-23 추가). `10` 은 방 조건 `room:` 의 안·사이(직전 유지)·밖·낡음(`D20`, 2026-10-01 추가·우분투 PASS 7) |

주의사항:

- **`context_aggregator`와 `fake_context.py`를 동시에 띄우면 안 된다.** 둘 다 공유 메모리
  writer라 서로 덮어쓴다. `run_qa.sh`가 사전 점검에서 막는다.
- e2e는 `sudo` 없이 데몬을 띄운다(사용자 권한이면 `allow_other`가 불필요). 마운트 지점은
  `mktemp -d`, 백업은 `/tmp/fuse_root/.qa_<PID>/` 하위만 쓰고 `trap`으로 항상 정리한다.
- 알려진 결함은 `qa_known_fail` 래퍼로 감싸 **KNOWN-FAIL로 집계**한다. 종료 코드에
  영향을 주지 않으며, 누가 고치면 `★ FIXED`로 알려준다. **`FAIL 0`이면 통과다.**
  (2026-09-06 확인 — e2e 스크립트에 남아 있는 래퍼는 없다. `F-1`은 2026-08-26에 벗겼고
  그 뒤 새로 감싼 것도 없으므로, `make qa`에 KNOWN-FAIL이 뜨면 새로 추가된 것이다.)

## 전체 스택 실행

`./test.sh run`은 전체를 빌드한 뒤 각 컴포넌트를 별도 터미널(gnome-terminal 또는
x-terminal-emulator)로 실행한다. 순서는 `context_aggregator` → `caafs_daemon`(FUSE 마운트)
→ `src/backend/api_server.py` → 프론트엔드 dev 서버 → 감지기들이다. `/etc/fuse.conf`에
`user_allow_other`가 있어야 한다. 환경변수: `CAAFS_MOUNT_DIR`(기본값 `/tmp/fuse_mount`),
`PORT`(API, 기본값 5000), `FRONTEND_PORT`(기본값 5173).

**`caafs_daemon`은 `sudo` 없이 띄운다**(2026-08-16 변경). root로 띄우면 데몬이 백업
디렉토리에 만드는 파일이 전부 root 소유가 되고, 일반 사용자로 도는 `api_server.py`가
거기에 `user.cafs.policy` xattr을 쓰지 못한다(`user.*` xattr은 파일 소유자만 설정
가능 — `POST /api/policy`가 전부 500). 마운트 자체에 root는 필요 없고(`fusermount3`이
setuid), `-o allow_other`도 `/etc/fuse.conf`의 `user_allow_other`로 일반 사용자가 쓸 수
있다. 감지기 중 `wifi_detector`만 `wpa_cli` 때문에 여전히 sudo가 필요하며, 감지기는
마운트를 건드리지 않으므로 데몬 권한과 무관하다.
경위는 `트러블슈팅/2026-08-16_웹UI_정책저장_500.md`.

`./test.sh webui`는 GUI 터미널 없이 aggregator·FUSE·API·프론트엔드만 헤드리스로 띄운다(감지기와
`external_app.py`는 제외 — 실제 하드웨어가 필요하므로 문맥이 비어 있는 것이 정상). `./test.sh stop`으로
정리한다.

`Run_All.sh`와 `Detector_test.sh`는 **개발 중 모듈 동작을 확인하려고 만든 스크립트이며,
현재 시연 경로가 아니다**(2026-08-24 확정). **QA 대상에서도 제외**한다 — `QA/테스트_매트릭스.md`
L 그룹에 항목이 없는 것은 누락이 아니라 의도다. 시연은 `test.sh run` 으로 하고, 동글 강제
라우팅이 필요하면 손으로 한다. `Run_All.sh` 는 인터페이스명이 하드코딩돼 있고 **기본 NIC 를
내리므로**, 환경이 다르면 시연 중 네트워크가 끊긴 채 멈춘다.

`Run_All.sh`는 같은 실행 순서의 하드웨어 종속 데모 버전이다 — 추가로 데모용 WiFi 동글을 가짜
게이트웨이로 설정하고(인터페이스명 `wlx90de803214ba`가 하드코딩됨), 트래픽을 그쪽으로 강제하기 위해
기본 NIC(`ens33`)를 비활성화하며, `wmctrl`로 창을 배치한다. 실행 전에 동글 인터페이스명을 로컬 환경에
맞게 수정해야 한다. `external_app.py`는 `../include/caafs_socket.h`를 상대경로로 읽으므로 반드시
`src/` 안에서 실행해야 한다.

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
  TUI 는 갱신마다 `draw_screen()` 이 `erase()` 후 위에서부터 누적 행으로 전부 다시 그린다(2026-10-13 변경, VM 미확인 —
  고정 행 번호라 구역끼리 겹치고 줄어든 목록이 화면에 남던 것을 고쳤다. 높이가 모자라면 맨 아래 줄에 잘린 행 수가 뜨니
  창을 키우면 된다. 값 확인은 화면보다 `GET /api/context`).
  BT 구역은 장치마다 `NAME` 도 보여 준다(2026-10-13 추가, VM 미확인 — 감지기가 이미 BlueZ `Alias`/`Name` 을 채워 보내던 것을
  화면에 출력만 했다. 비어 있으면 `-`, 이름 없는 장치는 BlueZ 기본 `Alias` 인 `AA-BB-…` 꼴로 보일 수 있다. `make` 만 다시 하면 된다).
- **`detector/*.c`** → `bt_detector_dbus`, `wifi_detector`, `gateway_detector`, `dev_detector`,
  `process_detector`. 각각 독립적으로 동작하며 신호 소스 하나씩을 폴링한다(D-Bus를 통한 BlueZ,
  `wpa_cli`, 기본 라우트/VPN 인터페이스, `libudev`, `/proc`). 결과를 `DetectorType`으로 태그된
  `DGRAM_Event`로 만들어 aggregator 소켓에 `sendto()`한다.
  감지기가 **누구에게(wpa_supplicant·BlueZ·udev·커널) 어떤 통로로(제어 소켓·D-Bus·netlink·`/proc`)** 묻는지와
  "어떻게 수집하나요" 예상 질문은 `Doc/claude/감지기_정보원.md`에 있다(2026-10-08 작성).
  감지기별 수집 수단·패키지·권한·측정 해상도·상한·제약은 `Doc/claude/감지기_사양.md`에 있다
  (2026-09-27 작성 — 예: `wifi:` 조건은 가장 센 AP 16개(`WIFI_CONTEXT_NEEDED`, 2026-09-30 5 → 16)하고만 비교하고, `subnet:`은 호스트 IP 문자열 완전 일치다).
  **WiFi 로 장소를 판정하는 방식 전체(현재 규칙·한계·계획·예상 질문)는 `Doc/claude/WiFi_장소판정.md`**,
  계획 정본은 `plans/PLAN_wifi_장소판정_2026-09-30.md`다(2026-09-30 작성 — 감지기 정리 → K-of-N → 검증 측정 → 방 등록 4단계).
  **1단계는 코드에 들어갔다**(2026-09-30 우분투 확인 — 빌드·`make test` 통과, `bss_exp=1 OK`, 핫스팟을 끄면 빠르게 사라짐.
  ~~`make qa` 는 `09_sema_timeout` 1건 FAIL(WiFi 무관, 별도 확인).~~ (2026-10-10 확인 — 테스트 스크립트 문제였고 고쳤다, `make qa` FAIL 0) `wifi_detector` 가 15초 주기로 스캔하고,
  -80 dBm(`WIFI_SIGNAL_FLOOR`) 미만은 공유 메모리로 안 보내며, 매 주기 `wpa_cli set bss_expiration_scan_count 1` 을 건다.
  15초 스캔이 연결된 WiFi 통신을 방해하면 `WIFI_SCAN_INTERVAL_SEC` 를 30 으로 되돌린다).
  **2단계(`wifi` 의 `min<K>` K-of-N)도 코드에 들어갔다**(2026-09-30 우분투 확인 — `make test` 통과·e2e `02` PASS 14·`npm test` 19 통과·웹 UI 확인. 판정 네 곳이 같은 규칙이다:
  `policy_eval.c` `wifi_min_k()`/`wifi_matches()`, `api_server.py` `split_wifi_condition()`/`_wifi_condition_matches()`,
  `external_app.py` `_split_wifi_condition()`/`_matches_wifi_condition()`, 프론트 `src/frontend/src/wifiCondition.js`.
  **판정 쪽 파이썬 두 곳은 이제 연결 AP 를 `wifi` 후보에 넣지 않는다**(C 와 맞춤). 확인은 `make test`·`make qa`·
  `cd src/frontend && npm test`. 웹 UI 기본 K 는 **여유(n−K) 1 을 남긴다**(n=3→2, 4 이상→3, 여유 0 이면 경고 — 2026-09-30 정지 측정 근거, `npm test` 재실행 필요).
  3단계(측정)는 연구실·집 일부 완료, 4단계(방 등록)는 착수 전).

  **값이 안 변해도 주기적으로 보내야 한다**(2026-09-20 확인 — `gateway_detector.c:272`는 30초
  주기마다 변화 여부와 무관하게 보내고, `dev_detector.c:327`은 udev 이벤트가 없어도 10초마다
  현재 목록을 재전송한다). 위 "문맥 갱신시간 초과 차단"이 `*_updated_at`만 보기 때문이다 —
  변할 때만 보내면 **조용한 축(장치를 안 꽂거나 게이트웨이가 그대로인 상태)이 살아 있는데도
  stale로 판정돼 잠긴다.** 감지기를 새로 만들거나 전송 조건을 바꿀 때는 이 계약을 먼저 볼 것.

  `process_detector`는 의도적으로 권한 없이
  실행된다 — `/proc/PID/exe`를 읽기 때문에 현재 사용자가 소유한 프로세스만 볼 수 있으며, root 데몬을
  보려면 sudo로 실행하도록 바꿔야 한다.

  **목록형 필드는 "빈 항목이 목록 끝"이라는 계약을 지켜야 한다.** 소비자
  (`policy_eval.c:105`, `api_server.py:211`, `context_aggregator.c:163`)가 전부 첫 빈 항목에서
  순회를 멈추기 때문이다 — 주변 BT/WiFi는 `rssi`/`signal == 0`, `connected_bt`는 `mac[0] == '\0'`이
  끝 표시다. 그래서 감지기는 **유효 개수만 채우고 나머지는 0으로 둔 채** 보내야 한다.
  내부 테이블은 swap-and-shrink로 원소를 빼면서 슬롯 데이터를 남기므로, 배열을 통째로 복사하면
  **이미 빠진 장치가 계속 살아 있는 것으로 읽힌다**(2026-08-27 수정 — `send_top20()`이
  `MAX_BT_DEVICE` 전부를 복사해 `RSSI_THRESHOLD`·`EXPIRE_SEC`이 무효였다. 지금은 `table_size`까지만
  복사한다. 감지기 TUI는 `table_size`까지만 그리므로 **화면만 보면 정상으로 보인다** — 새 목록형
  필드를 추가하면 화면이 아니라 `GET /api/context`로 확인할 것).
  BT 임계·만료 상수는 `include/caafs_struct.h`에 있다(`RSSI_THRESHOLD -80`, `EXPIRE_SEC 60`).
  **값을 바꾸면 `make -C detector clean`이 필요하다** — `detector/Makefile`의 `%.o:%.c` 규칙에
  헤더 의존성이 없어 재컴파일을 건너뛴다. 경위는
  `트러블슈팅/2026-08-27_BT장치가_목록에서_안빠진다.md`.
- **`src/fuse_passthrough.c`** → 바이너리 `caafs_daemon`(`src/policy_eval.c`와 함께 링크됨). 실제 백업
  디렉토리(`rootdir = "/tmp/fuse_root"`, 하드코딩됨) 위에 마운트되는 FUSE3 passthrough 파일시스템.
  aggregator가 소유한 공유 메모리 세그먼트에 읽기 전용으로 붙는다. `readdir`/`open`/`write` 등이
  호출될 때마다 대상 파일의 `user.cafs.policy` xattr을 읽어 현재 공유 메모리 문맥과 대조 평가한다.
  평가는 두 단계다:
  - `evaluate_policy_node()` — 한 노드(파일/폴더)에 등록된 여러 정책 줄을 평가하고
    `policy_severity()` 순위(`show` 5 > `deny+hide`/legacy `hide` 4 > `deny` 3 > `read_only` 2 >
    `auto_run` 1)로 하나를 고른다(`fuse_passthrough.c:504`). 정책 xattr 은 크기를 조회해
    `malloc` 하므로 **길이 상한이 없고**, 읽기에 실패하면 `POLICY_DENY`(fail-close)다.
    단 `ENOENT`(아직 없는 경로)는 `ENODATA` 와 같이 통과다 — `create`/`rename_to` 는
    없는 경로를 판정하므로, 막으면 **마운트에서 새 파일을 못 만든다**(2026-08-26 수정).
    문맥은 `shm_snapshot()`으로 **노드당 한 번만** 세마포어 안에서 복사해 모든 줄이 같은
    문맥으로 판정된다(왜 복사해서 쓰는지는 `Doc/claude/문맥_스냅샷.md`). **`api_server.py`의 미리보기(`_policy_severity()`)는 아직 hide를
    구분하지 않아** `deny` vs `deny+hide`가 같이 걸리면 화면 표시가 데몬 판정과 갈릴 수 있다
    (결함 F-13, 차단 여부는 동일).
  - `resolve_policy()` — 대상 경로 → 부모 → 루트 순으로 올라가며 가장 가까운 유효 정책을 찾는다
    (폴더 정책 상속). **`POLICY_ALLOW`가 아닌 상태를 처음 만난 노드에서 즉시 멈춘다**
    (`fuse_passthrough.c:664`). `show`와 `auto_run`도 `ALLOW`가 아니므로 **자식의 그 한 줄이
    조상 탐색을 끊는다 — 부모의 `deny`/`read_only`를 아예 안 본다.**
    이는 **의도된 설계**다(`PolicyPriorityDesign.md` 규칙 4: "자기 자신에게 매치되는
    `auto_run` 줄이 있으면 … 조상 탐색을 멈춘다"). 그래야 막아둔 폴더 안의 파일을
    `auto_run`으로 열 수 있다.
    다만 **막아둔 폴더 안에 `auto_run`을 걸면 그 파일의 차단이 풀린다**는 뜻이기도 하다
    (결함 목록 F-5, 매트릭스 `E20`). 2026-08-23 이전 이 문서는 반대로 적혀 있었다.

  결과 코드는 `include/policy_eval.h`의 `enum PolicyStatus`다: `POLICY_ALLOW`(0), `POLICY_HIDE`(1),
  `POLICY_DENY`(2), `POLICY_READ_ONLY`(3), `POLICY_DENY_HIDE`(4), `POLICY_SHOW`(5),
  `POLICY_AUTO_RUN`(6).

  **문맥 갱신시간 초과 차단**(2026-09-20 확인 — 구현돼 있다. 문서 네 곳이 "미구현"으로
  남아 있던 것을 같은 날 정정했다) — 줄 하나를 평가할 때 조건 비교와 `mode` 적용보다
  **먼저** `policy_context_timeout()`이 돈다. 그 줄이 **실제로 참조하는 축**의
  `*_updated_at`이 임계를 넘었으면 조건과 무관하게 `POLICY_DENY`이고, 액션 문자열은
  `CONTEXT_TIMEOUT`(`POLICY_ACTION_CONTEXT_TIMEOUT`, `policy_eval.h:10`)다
  (`policy_eval.c:571`). **감지기를 죽여 문맥을 얼리는 우회를 막는 fail-close**다 —
  정책을 건드리지 않고 판정을 고정하는 것이 원래 가능했다.
  **이 문자열은 20바이트를 넘으면 안 된다** — 팝업 메시지의 액션 칸(`DGRAM_External.ops`)이
  20바이트라, 길면 잘린 채 전달된다.

  | 축 | 임계 | 보는 필드 |
  |---|---|---|
  | `bt` | 30초 | `bt_updated_at` |
  | `wifi` | 90초 | `wifi_updated_at` |
  | `process` | 5초 | `process_updated_at` |
  | `device` | 30초 | `device_updated_at` |
  | `network` 의 `gw:`/`subnet:`/`vpn:` | 90초 | `gateway_updated_at` |
  | `network` 의 `connected_wifi:` | 90초 | `connected_wifi_updated_at` |
  | `network` 의 `connected_bt:` | 30초 | `connected_bt_updated_at` |

  상수는 `policy_eval.c:381-385`에 있다. `network` 필드는 **토큰별로 갈라서** 각기 다른
  타임스탬프를 본다(`:464-489`).
  - **조건이 `X`(무제약)인 축은 검사하지 않는다.** 안 그러면 감지기 없이 도는
    `./test.sh webui` 구성과 시간 조건만 쓰는 정책까지 전부 잠긴다.
  - 갱신시각이 `0`(감지기가 한 번도 안 뜸)이거나 **미래**인 것도 stale로 친다.
  - **하드웨어가 없는 축을 정책에 쓰면 그 기기에서는 항상 차단된다**(2026-09-27 확인 — WiFi 감지기는
    스캔 실패 시 안 보내고 BT 감지기는 어댑터가 없으면 종료해 갱신시각이 멈춘다. 의도된 fail-close이니
    WiFi·BT 없는 데스크톱에서는 그 축을 `X`로 두면 된다).
  - 그래서 `gateway_detector`(30초)와 `dev_detector`(10초)의 **주기 재전송이 전제 조건**이다.
    값이 안 변해도 보내야 조용한 축이 오판으로 잠기지 않는다.
  - **막힌 이유가 팝업에서 구분된다** (2026-09-22 — 차단 세 경로(`caf_read`·`caf_open`·
    `check_modification_policy`)가 전부 판정 액션을 그대로 실어 보내고, `show_popup()` 이
    `CONTEXT_TIMEOUT` 을 받으면 제목·문구를 갈라 보여준다. **수신 쪽 `valid_actions` 에
    넣지 않으면 조용히 사라진다** — 필터가 `DENY`/`hide`/`read_only` 만 통과시킨다).
    `read_only` 는 예전부터 `read_only_BLOCK` 으로 갈려 있었다.
  - **`read` 캐시도 stale 을 본다** (2026-09-20 구현·실측 — `ctx_watch()` 가 `memcmp` 외에
    `policy_context_stale_mask()` 의 낡음 전이·스냅샷 실패·분 경계에도 세대를 올린다.
    열어 둔 fd 가 문맥이 낡자 1초 안에 `EACCES` 로 막혔고 `make qa` PASS 69 / FAIL 0.
    계획서 `plans/PLAN_read캐시_신선도_2026-09-20.md`, 매트릭스 `E26`).
  - **단 커널 페이지 캐시에서 나오는 `read` 는 못 막는다** (2026-09-20 실측 —
    FUSE 기본 설정이라 같은 fd 로 같은 오프셋을 다시 읽으면 `caf_read` 가 **호출되지
    않는다.** `posix_fadvise(DONTNEED)` 로 캐시를 버리면 막히고 안 버리면 계속 읽힌다.
    **"열어놓고 나가기" 가 작은 파일에서는 그대로 뚫린다** — `caf_open` 에서
    `fi->direct_io = 1` 이면 닫히나 ~~성능·`mmap` 영향을 봐야 해서 보류.~~
    **안 켜기로 했다**(2026-09-23 결정 — 범위 밖 한계로 두고 `README.md` 위협 모델
    "이미 읽어간 데이터" 행이 그 한계다. 켜야 하면 `caf_open` 한 줄 + 성능·`mmap` 확인).
    매트릭스 `E27` 🔒, `기타/할일_원본/고칠것_우선순위.md` P0-38).
  - **`api_server.py`의 미리보기는 신선도를 보지 않는다** — 웹 UI 표시가 데몬 판정과 갈린다
    (매트릭스 `F10`).
  - **`external_app.py`의 `auto_run`/`auto_close`는 신선도를 본다**(2026-09-30 구현, 2026-10-10 우분투 확인 —
    `make test-python` 통과, `make qa-autorun` 열기·닫기·재진입 정상. 매트릭스 `H19`). 임계는
    `CONTEXT_TIMEOUT_SEC` 로 **`policy_eval.c:381-385` 의 사본**이라 한쪽을 바꾸면 다른 쪽도 바꾼다.
    참조 축이 낡으면 "판단 불가"로 열지 않고 `auto_close` 창은 닫는다(`auto_close` 가 아니면
    `triggered` 유지 — 다시 신선해져도 재오픈 안 함). 문맥 API 가 **2회 연속** 실패해도 같다
    (`CONTEXT_FAIL_LIMIT`, 시간 조건만 쓰는 정책은 계속 판정). 계획서 `plans/PLAN_auto_run_신선도_2026-09-30.md`.

  정책 검사가 걸린 콜백은 `open`/`read`/`write`/`truncate`/`create`/`unlink`/`rename`/`mkdir`/
  `rmdir`/`chmod`/`readdir`(hide)/`getattr`·`opendir`(hide 계열만 `-ENOENT`)/`setxattr`·
  `removexattr`/`copy_file_range`다. 이 중 셋은 성격이 다르다:
  - **`read`**(`:1521`) — 이미 열어 둔 파일도 문맥이 바뀌면 여기서 막힌다.
    **(2026-10-10 확인 — 아래 판정 캐시·TTL 1초는 머지로 없어졌다. 지금 `read_policy_status()`
    (`:2963`)는 매 read 판정하고, **정책 파싱 캐시**만 쓴다. 이 캐시는 정책 세대 토큰 파일
    (`CAAFS_POLICY_GENERATION_FILE`, 기본 `/tmp/caafs-policy-generation`)이 바뀔 때만 버려진다
    — `api_server.py`·`qa_set_policy` 는 쓸 때 토큰을 올리므로 즉시 반영되고, 토큰 없이 백킹에
    직접 `setfattr` 하면 다른 토큰 갱신·데몬 재시작 전까지 반영이 안 된다. 직접 쓰는 도구는
    `src/policy_generation.py` 의 `begin/finish_policy_cache_update()` 로 감싸면 된다)**
    ~~매 read마다
    조상까지 xattr을 훑지 않도록 `read_policy_status()`(`:1477`)가 `(문맥 세대, 경로) → 판정`을
    `__thread` 1엔트리로 캐시하고, `ctx_watch()`가 변화를 감지하면 `ctx_generation`을 올려
    무효화한다. **반영 지연은 문맥 변화 최대 0.2초, 정책 변경 최대 1초**.
    **캐시는 같은 초 안에서만 쓴다(TTL 1초)**(2026-09-23 추가 — 세대가 모르는 변화가 둘이다:
    웹 UI 의 정책 변경(백킹 파일에 직접 씀, `E28`)과 `ctx_watch` 정지(세대가 영영 안 올라
    fail-open, `E29`). 전체 스택에서는 `process_detector` 가 1초마다 보내 세대가 이미 매초
    오르므로 부하 차이가 없다. 2026-09-23 우분투 확인 — `make test-c` PASS, e2e PASS 77 / FAIL 0,
    정책을 건 뒤 열어 둔 fd 가 0.4초 만에 막혔다).~~
    **세대를 올리는 조건은 넷이다**(2026-09-20 확장) — 문맥 **값** 변화(`memcmp`), **낡음 상태**
    변화(`policy_context_stale_mask()`, `policy_eval.c:401`), **스냅샷 실패**(전 축 낡음으로
    취급), **분 경계**(시간 조건은 분 해상도라 1분마다 재평가). 판정이 값·신선도·현재
    시각 셋에 의존하므로 `memcmp` 하나로는 원리상 모자란다 — `memcmp` 는 "달라졌나" 를
    묻고 신선도는 "갱신되고 있나" 를 묻는다.
    캐시는 판정 **액션 문자열도 같이** 들고 있어 `CONTEXT_TIMEOUT` 이 로그·팝업에 그대로
    나간다. 구조와 그림은 `Doc/claude/read_판정_캐시.md`.
  - **`setxattr`/`removexattr`**(`:1732`, `:1823`) — `user.cafs.policy`는 문맥과 무관하게
    무조건 `-EACCES`다. **마운트를 통해서는 정책을 못 바꾼다**(`api_server.py`는 백업 경로로
    직접 쓰므로 영향 없음). 다른 이름의 xattr은 일반 수정 정책 판정을 거친다.
    **읽기도 막는다**(2026-09-30 추가, 2026-10-01 우분투 확인 — `caf_getxattr`은 `user.cafs.policy`면 `-ENODATA`,
    `caf_listxattr`은 목록에서 그 이름을 뺀다. 정책 조건(BSSID·MAC·방 지문)이 위치 정보라서다.
    ext4의 `trusted.*`처럼 마운트 사용자에게는 없는 것으로 보인다. 데몬·`api_server.py`·`external_app.py`·
    QA(`qa_backing_path`)는 백킹을 읽으므로 영향 없음. 매트릭스 `E32`, e2e `02` 케이스 9)
  - **`copy_file_range`**(`:1866`) — 원본·사본 양쪽을 판정한 뒤 커널 복사를 돌리고,
    첫 조각(`off_out == 0`)에서 **원본의 정책 xattr을 사본에 승계한다.** 핸들러가 없으면
    커널이 read/write로 폴백하지만, 구현한 이상 여기서 직접 판정해야 우회가 안 생긴다.
    이 때문에 `cp`가 커널에서 이 경로로 내려가면 **사본에도 정책이 따라붙는다.**
    (2026-09-17 실측 — Ubuntu 22.04 VM 에서 **커널이 이 콜백을 아예 안 부른다.** `cp`도
    `os.copy_file_range()` 직접 호출도 안 탄다 — syscall 은 성공을 반환하는데
    `op=copy_file_range` 로그가 0줄이다. 커널이 FUSE로 안 보내고 VFS에서 read/write로
    폴백하기 때문이다. 실제로 정책을 붙이는 것은 아래 `copy_hint`이고, 이 핸들러는
    **현재 환경에서 도달 불가**다(`E24` 🔒). 코드는 남긴다 — 커널 조건이 바뀌어 이 경로가
    열리면 판정 없는 복사가 우회 구멍이 된다)

  **복사 승계**(2026-08-26 추가) — 커널이 `copy_file_range`를 안 태우면 `cp`는 데몬 눈에
  "새 파일 만들고 쓰기"로만 보여 사본에 정책이 안 붙는다. 그래서 `caf_open`이 **정책 있는
  파일을 읽기로 열 때** 그 정책을 호출자 pid·시각과 함께 8칸 배열에 적어 두고
  (`copy_hint_remember`), 같은 pid가 **5초 안에** 만든 새 파일에 붙인다
  (`copy_hint_apply`, 붙이면 `[POLICY_COPY]` 로그). 파일 관리자 붙여넣기도 같은 경로다.
  **두 승계 경로는 로그 문자열이 다르다** — `copy_hint_apply`는 `[POLICY_COPY] path=…`(`:866`),
  `caf_copy_file_range`는 `[POLICY_COPY] src=… dst=…`(`:1952`). 어느 쪽이 실제로 붙였는지는
  이것으로만 갈린다(2026-09-17 확인 — `cp`는 `path=` 형식이 찍힌다. `테스트결과/09170008/`).
  한 번 쓰면 칸을 비우고, FUSE 요청 밖(단위 테스트)에서는 pid가 0이라 아무 일도 하지 않는다.
  **정책 파일을 읽은 직후 5초 안에 만든 무관한 새 파일에도 붙는다**(알려진 오탐,
  `plans/PLAN_복사시_정책승계_2026-08-26.md` 4-2 미구현).
  동작 원리·상수 근거·경로 판별법은 `Doc/claude/복사시_정책승계.md` 에 그림과 함께 있다.

  **저장 시 정책 보존**(2026-10-13 구현·우분투 확인 — 매트릭스 `E33`, LibreOffice `.pptx` 마운트 저장에서
  `[POLICY_KEEP]` 확인, 원문 `테스트결과/10131711/`, 경위 `트러블슈팅/2026-10-13_저장하면_정책이_사라진다.md`) — 편집기는
  "임시 파일 생성 → 쓰기 → `rename`(임시 → 원본)" 으로 저장해 원본 inode 와 함께 정책이
  버려진다(LibreOffice 실측, `copy_hint` 는 5초가 지나 못 붙인다). 그래서 `caf_rename` 이
  `rename()` 직전 `rename_keep_policy()` 로 **덮어쓰일 파일의 정책을 정책 없는 들어올 파일에
  옮긴다**(`[POLICY_KEEP]` 로그). 들어올 파일에 자기 정책이 있으면 그쪽이 이기고,
  옮기기에 실패하면 `rename` 을 거부한다(fail-close). **의도된 부수 효과: 정책 없는 파일로
  `mv` 덮어쓰기해도 옛 정책을 물려받는다**(편집기 저장과 구분 불가, 보호가 느는 방향).
  `auto_run` 으로 연 문서도 이제 마운트로 열려 이 보존을 탄다(2026-10-13 변경·우분투 확인 — `H21`, 아래 `auto_run` 절).
  확인은 `make clean && make`·`make test-c`·`bash QA/e2e/07_move_copy_policy.sh --only 8`.

  거부되거나 읽기 전용 제한에 걸린 접근은 Unix 데이터그램 소켓(`EXT_SOCK_PATH`, `/tmp/caafs_ext_sock`)을 통해
  `src/external_app.py`로도 전달되어 데스크톱 팝업을 띄우며, 공유 메모리 문맥이 바뀔 때마다
  `/tmp/caafs.sock`으로 `"r"` 데이터그램을 보내 `caafs_refresh.py`(Nautilus 확장)가 파일 관리자 창을
  자동 새로고침하게 만든다. 문맥 감시(`ctx_watch()`)는 0.2초마다 돌지만 **새로고침 신호는
  최소 3초 간격**으로 몰아서 보낸다(`REFRESH_MIN_INTERVAL_SEC`) — 그 속도로 reload 하면
  파일 관리자에서 더블클릭이 씹힌다. 변화 자체는 매번 `fuse_log.txt`에 남는다.
  **이 지연이 정책 반영을 늦추지는 않는다.** 정책 집행은 매 syscall마다 하므로 문맥이
  바뀐 순간부터 `deny`/`read_only`가 걸린다. 늦게 따라오는 것은 `hide` 걸린 항목이
  목록에서 사라지는 **화면**뿐이고, 그 사이 그 파일을 클릭해도 `deny`가 같이 걸려 있어
  막힌다. 그래서 간격을 짧게 잡을 이유가 없다.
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
  `caafs_struct.h`/`api_server.py`와 다르다**는 점에 주의. 정책 쪽도 `auto_close`를 독립 액션으로
  제공하고 **자체 11필드 문자열**을 생성해 WEB/API 형식과 어긋난다 — 액션이 4종이 아니고,
  `mode:` 접미어도 `weekdays`도 없다(2026-09-13 확인 — 현행 포맷은 아래 "정책 포맷" 절 참조.
  같은 11필드라도 **자리 배치가 다르다**). 구조체 레이아웃이나 정책
  포맷의 근거로 삼지 말고 구식/미동기화된 클라이언트로 취급할 것.
- **`caafs_refresh.py`** → GNOME 파일(Nautilus) 파이썬 확장. `/tmp/caafs.sock`을 감시하다가 FUSE
  데몬으로부터 알림을 받으면 마운트 URI 하위에서 열려 있는 창에 `reload` 액션을 발생시킨다.

### 공유 계약(C와 Python 양쪽에서 동기화 상태를 유지해야 함)

- **`include/caafs_struct.h`**가 공유 메모리에서 쓰이는 바이너리 `Context` 레이아웃의 단일 진실
  공급원(single source of truth)이다. `src/backend/api_server.py`가 `ctypes.Structure`로 필드
  하나하나를 그대로 미러링하고 있으므로, 한쪽을 바꾸면 다른 쪽도 같이 바꿔야 한다 — 그렇지 않으면
  읽기 결과가 소리 없이 어긋난다(필드가 밀리면서 바뀐 필드 이후 모든 값이 쓰레기 값이 됨). 같은
  헤더에 있는 `DGRAM_Event`는 감지기 → aggregator 소켓 메시지의 와이어 포맷이며 `DetectorType` enum으로
  태그된다. `Context` 끝의 `*_updated_at` 7필드(`caafs_struct.h:154-160`)는 aggregator가 해당
  섹션을 갱신할 때만 쓰며, **정책 판정이 이 값으로 신선도를 본다** — 필드를 지우거나 갱신을
  빠뜨리면 그 축을 쓰는 정책이 전부 차단된다.
- **`include/caafs_socket.h`**는 aggregator와 모든 감지기가 공유하는 Unix 소켓 경로(`AGGREGATOR_SOCKET`)와
  FUSE 데몬의 외부 팝업용 소켓(`EXT_SOCK_PATH`)을 정의한다.
- **`include/shm_context.h`**는 `SHM_NAME`/`SEM_NAME`을 정의하며, aggregator(writer),
  `caafs_daemon`(reader), `api_server.py`(reader), `cli_configurator.py`(reader)가 동일하게 사용한다.
  **세그먼트 크기가 `sizeof(Context)`와 다르면 `caafs_daemon`은 마운트하지 않고 종료
  코드 1로 끝난다**(`main()`의 `shm_check_size_before_mount()`) — 터미널에 원인과 조치를,
  `fuse_log.txt`에 `shm size mismatch … refusing to start`를 남긴다. 그대로 읽으면
  세그먼트가 작을 땐 `SIGBUS`로 죽고 클 땐 필드가 어긋난 값으로 판정하기 때문이다
  (2026-09-23 추가·실측 — 100B·1MB 시작 거부, 세그먼트 없음 정상 마운트. `테스트결과/09231509/`).
  **세그먼트가 없으면(수집기 미실행) 예전처럼 마운트한다.** 마운트 뒤 `shm_attach()`에서도
  한 번 더 보고, 그때 다르면 종료 대신 매핑만 하지 않는다(정책 파일 거부).
  **이름 선점도 막는다**(2026-09-30 구현, 우분투 미확인 — 매트릭스 `E31`). 수집기는 시작할 때
  공유 메모리 객체·세마포어를 지우고 `O_EXCL` 로 새로 만들며, **못 지우면(다른 계정 소유) 시작하지
  않는다.** 수집기 소켓은 umask 077 로 `bind` 해 `srwx------`(같은 계정·root 만 전송). 데몬은
  `shm_open` 이 `ENOENT` 외로 실패하거나 소유자가 자기 계정이 아니면(`shm_owner_ok()`) 시작을
  거부한다. **그래서 수집기를 재시작하면 데몬도 재시작해야 한다** — 데몬은 `caf_init` 에서 한 번만
  붙어 옛 객체를 보다가 90초 안에 전부 stale 로 차단된다(결함 아님). 같은 계정의 다른 프로세스는
  범위 밖이다. 손 확인은 `QA/수동_체크리스트.md` §5-1, 계획서 `plans/PLAN_공유메모리_선점방지_2026-09-30.md`.
  크기가 다른 것은 **수집기와 데몬이 서로 다른 `caafs_struct.h`로 빌드됐다**는 뜻이다 —
  루트 `Makefile`의 `%.o:%.c` 규칙에 헤더 의존성이 없어 헤더만 바꾸면 둘 다 재빌드되지 않고,
  한쪽 `.c`만 고치면 그쪽만 새 헤더로 빌드된다. **헤더를 바꿨으면 `make clean && make`.**
  `fake_context.py`는 `api_server.py`의 `ctypes` 사본으로 크기를 정하므로, 사본이 어긋나면
  e2e 에서 데몬이 안 뜬다. 크기는 같고 필드 순서·타입만 다른 경우는 못 잡는다.
  **세마포어 대기에는 상한이 있다**(2026-09-23 구현, 2026-10-10 우분투 확인 — e2e `09` PASS 17. 매트릭스 `E30`).
  데몬 `shm_snapshot()`은 `sem_timedwait` 200ms(`SHM_SEMA_TIMEOUT_MS`), `api_server.py`는
  `acquire(timeout=0.2)`다. 못 얻으면 데몬은 문맥 없이 판정해 **문맥 조건이 있는 정책 줄만
  `DENY`(`CONTEXT_TIMEOUT`)**, 시간 조건만 있는 줄은 평소대로이고 판정마다 200ms가 걸린다.
  API는 `{"error": …}`를 돌려준다. **수집기는 시작할 때 `sem_unlink`로 옛 세마포어를 버린다** —
  쥔 채 죽어 값 0 으로 남은 것을 새로 만들기 위해서다. 그래서 **수집기만 다시 띄우면 데몬도
  다시 띄워야 한다**(떠 있는 데몬은 옛 세마포어를 계속 쓴다). `./test.sh stop`은 끝에
  `/dev/shm/caafs_context`·`sem.caafs_sema`를 지운다. 재현은 `QA/tools/hold_sema.py`, 자동 검사는
  e2e `09_sema_timeout`(2026-10-10 확인 — 케이스 5 는 `timeout --foreground` 가 있어야 수집기가 뜬다.
  스크립트를 고쳐 `make qa` 전체 PASS 106 / FAIL 0).
- **`include/policy_eval.h`**는 `enum PolicyStatus`, 액션 문자열 상수
  `POLICY_ACTION_CONTEXT_TIMEOUT`(`"CONTEXT_TIMEOUT"`), `policy_eval_line()`과
  `policy_eval_line_at()`을 선언한다. 구현은 `src/policy_eval.c`에 있고 `caafs_daemon`과
  `tests/c/test_fuse_policy.c`가 함께 사용한다.
- **`include/action_event.h`**는 `ActionEvent`/`ActionType`을 정의하지만 **현재 어느 소스에서도
  include하지 않는다**(미사용 헤더).

### 정책 포맷 (`user.cafs.policy` xattr)

파이프(`|`)로 구분되며, 개별 백업 파일에 줄바꿈으로 구분된 규칙 한 줄씩 설정된다.
**현재 정식 포맷은 조건 9필드 + 선택 필드 2개 + `mode:` 접미어다** —
`api_server.py`의 `format_policy_string()`이 항상 이 형태로 직렬화한다
(2026-09-13 갱신 — `weekdays`·`mode:` 반영):

```
rule_id|start|end|wifi|bt|process|network|device|action[|option][|weekdays]|mode:match|mismatch
```

- `option`은 `action`이 `deny`/`auto_run`일 때만 붙는다
- `weekdays`는 `X`가 아닐 때만 붙는다
- **`mode:`는 항상 마지막에 붙는다.** 값이 아니라 **접두어**이므로 `|match|`가 아니라
  `|mode:match|`로 쓴다 — 파서가 마지막 필드의 `mode:` 접두어로 판별한다

| 필드 | 의미 | 값 예시 |
|---|---|---|
| `start` / `end` | 시각 범위, 쉼표로 여러 구간. `H` 또는 `H:MM` — **분은 두 자리·1분 단위**. 분을 안 적으면 00분(`18` = 18:00) | `9,13` / `09:15,22:30` |
| `wifi` | 주변 WiFi BSSID 목록. 첫 항목에 `min<K>` 를 두면 **물리 AP K 대 이상**(로컬 관리 MAC 제외, 앞 5바이트가 같으면 한 대). 없으면 하나만 맞아도 참(2026-09-30 추가·우분투 확인 — 매트릭스 `D18`) | `min3,aa:bb:cc:dd:ee:ff,…` |
| `bt` | 주변 블루투스 MAC 목록 | `11:22:33:44:55:66` |
| `process` | 실행 중 프로세스 경로 목록 | `/usr/bin/chrome` |
| `network` | 접두어 있는 네트워크 조건 | `gw:<mac>`, `subnet:<cidr>`, `vpn:on`/`vpn:off`, `connected_wifi:<bssid>`, `connected_bt:<mac>` |
| `device` | 연결 장치 조건 | `device:<subsystem>:<model>:<serial>:<name>` |
| `action` | `deny` / `read_only` / `auto_run` / `show` | — |
| `option` | `true`/`false`. `deny`면 `hide`, `auto_run`이면 `auto_close` | — |
| `weekdays` | **ISO 요일 CSV(월=1 … 일=7).** 제약 없으면 생략하거나 `X` | `1,2,3,4,5` |
| `mode` | `mode:match`(조건이 맞을 때) / `mode:mismatch`(조건에서 **벗어났을 때**) | `mode:mismatch` |

- **공식 액션은 4가지**(`api_server.py`의 `VALID_ACTIONS`): `deny`, `read_only`, `auto_run`, `show`.
  `hide`와 `auto_close`는 독립 액션이 아니라 10번째 `option` 필드로 표현되는 옵션이다. 예전 액션
  문자열 `hide`는 `deny` + `hide=true`로 해석된다.
- `show`는 명시적 허용이며, 부모 폴더의 제한 상속을 현재 노드에서 끊는 override 역할을 한다.
- 어느 조건 필드든 `X`(또는 빈 값)이면 "제약 없음" / 항상 매칭됨을 뜻한다. 조건들은 전부 **AND**로
  결합된다.
- **필드 안의 값끼리는 OR** 다 — 단 **`network` 필드는 접두어(종류)가 다르면 AND, 같으면 OR** 다
  (2026-09-30 변경, 2026-10-01 우분투 확인 — 전에는 전부 OR 라 `gw:…,vpn:on` 이 "둘 중 하나" 였고 지금은 "둘 다".
  판정 세 곳 `network_matches()`·`_network_condition_matches()`·`_matches_network_condition()` 이 같은 규칙.
  매트릭스 `D19`). 접두어 없는 값은 값 전체가 한 종류라 문맥에 없으면 불일치다
- **`network` 의 `room:` 토큰(방 조건)** — `room:<이름>~<범위>~<BSSID12자리>=<dBm>;…` 처럼 **지문을 정책 안에** 담는다
  (2026-10-01 판정 코어 구현·우분투 확인. 같은 날 등록 API·`auto_run` 도 구현·우분투 확인(`make test` 파이썬 151 통과, e2e `02` PASS 16) — 웹 UI 는 정책 폼의 방 조건(`RoomSelector`, `src/frontend/src/roomCondition.js`)이다 — 같은 날 `npm test`·빌드·e2e `10_room` 통과, **실제 방에서 안·밖이 갈리는지는 미확인**(`QA/수동_체크리스트.md` §5-3). API: `POST /api/room-capture`(이름·범위 → 최근 스캔으로 지문을 만들어 **서버 메모리에만** 두고 `ref`), `GET /api/room-capture/<ref>`(pending 이면 다시 시도. 응답 `eta_sec` 는 남은 초 추정이고 웹 UI 가 "약 N초 남음" 으로 1초마다 줄여 보여 준다 — 2026-10-14 추가, 우분투 미확인. `make test-python`·`npm run build` 로 확인), `GET /api/rooms?path=`(이름 목록). 정책 저장 때 `room:이름@ref`·`room:이름` 을 서버가 지문으로 바꿔 넣고, 모든 응답에서는 `room:이름` 으로 줄인다(지문은 브라우저로 안 나간다). `room:` 정책은 미리보기 불가. 파이썬 판정은 `src/room_match.py` 하나를 api_server·external_app 이 같이 쓴다(C 와 같은 규칙·같은 테스트 표).
  계획 `plans/PLAN_wifi_방등록_2026-09-30.md` 묶음 3, 매트릭스 `D20`). 계산은 `src/room_match.c`(순수 함수:
  거리·중앙값·3상태), 상태(최근 3회 스캔·지문별 직전 안/밖)는 데몬 `daemon_room_judge()` 가 들고
  `policy_set_room_judge()` 로 `policy_eval.c` 에 등록한다(등록이 없으면 상태 없이 "거리 ≤ T_in"). 범위 좁게 8/12·보통 10/14·넓게 12/16,
  신선도는 `wifi_updated_at`(90초). **`src/room_match.c` 가 생겨 `make clean && make` 가 필요하다**.
  스캔에서 안 보인 AP 는 `ROOM_MISSING_DBM` **-90** 으로 친다(2026-10-14 변경, 우분투 미확인 — -95 면 하한 -80 근처 AP 가 들락거릴 때
  제자리에서도 거리가 16~24 로 튀었다. `include/room_match.h`·`src/room_match.py`·`QA/tools/wifi_survey.sh` 가 같은 값.
  헤더라 **`make clean && make`** 후 `make test`, 계획 `plans/PLAN_방판정_없는AP_-90_2026-10-14.md`)
- 시간 범위는 넘어갈 수 있다: `start > end`이면 `분 >= start || 분 <= end`로 매칭한다(밤을 넘기는
  범위). **밤을 넘긴 구간에 요일 조건이 걸리면 시작한 날의 요일로 판정한다**
  (`policy_eval.c:200` — 금요일 23시 시작 구간은 토요일 새벽까지 "금요일"이다).
- **분은 1분 단위다**(2026-09-16 변경 — 한동안 30분 슬롯(`:00`/`:30`)만 받았고 옛 `18` 을
  18:59 로 읽었다. 지금은 `09:15` 같은 값이 그대로 저장·판정되고 `18` 은 18:00 이다.
  ~~**이미 저장된 `H` 형식 정책은 끝이 59분 짧아졌으니** 시연 전에 걸어둔 정책을 한 번 확인할 것.~~
  (2026-09-16 — 해당 없다. 백킹 루트가 `/tmp/fuse_root` 라 재부팅마다 비므로 남아 있는 옛 정책이 없다)
  계획서 `plans/PLAN_시간조건_분단위복원_2026-09-16.md`).
  웹 UI 는 `<input type="time">` 한 칸으로 받는다 — 값이 24시간 `HH:MM` 이라 저장 포맷과 같다
- **`mode:mismatch`는 조건이 하나라도 어긋나면 적용된다.** "이 문맥을 벗어나면 잠근다"를
  표현하는 수단이며, 조건 필드는 여전히 **긍정으로만** 쓴다(조건별 부정 문법은 없다).
  **조건이 하나도 없는 `mismatch`는 거부된다** — 파서·API·`auto_run` 세 경로가 모두 막는다.
  "조건 없음 + 벗어남"은 논리적으로 "항상 차단"이라 실수로만 만들어지는 정책이기 때문이다.
- 하위 호환: 4 / 6 / 7 / 8 / 9 / 10 / 11필드 옛 포맷도 여전히 파싱되며, `mode:`가 없으면
  `match`로 읽는다. 7필드는 마지막 값이 `true`/`false`인지에 따라 `...|process|action` 인지
  `...|action|option` 인지 구분하고, 10필드는 마지막 값이 `true`/`false`면 `option`,
  아니면 `weekdays`다.
- **필드 수를 세는 기준이 두 가지다** — C 파서는 `mode:`를 떼어낸 뒤의 개수
  (`format_part_count`)로 분기하고, 저장된 문자열은 `mode:`를 포함한다.
  C 파서는 총 12필드를 넘으면 `POLICY_ALLOW`를 반환한다(`policy_eval.c:427-438`).
- **한 파일의 정책 blob 전체는 3900B 를 넘을 수 없다**(2026-09-16 추가 —
  `api_server.py`의 `MAX_POLICY_BLOB_BYTES`. ext4 xattr 한 블록(4096B)에서 헤더·엔트리·이름
  몫과 C 고정 버퍼(`fuse_passthrough.c`의 `COPY_HINT_MAX` 4096) 여유를 뺀 값이다.
  넘으면 `setxattr` 전에 `400 policy_too_long`이고, 통과해도 파일시스템이 거부하면
  (`ENOSPC`/`E2BIG`/`ERANGE`) 역시 400이다. 규칙을 더 걸려면 기존 규칙을 지워야 한다)
- 이 포맷은 **세 곳에서 각각 독립적으로 파싱된다** — C의 `src/policy_eval.c`
  (`policy_eval_line()`, FUSE 데몬과 C 테스트가 공유), Python의 `api_server.py`
  (`parse_policy_string()` / `format_policy_string()`), 그리고 `external_app.py`의
  `ContextRegistry._parse_policy()`. 포맷을 바꾸면 셋 다 맞춰야 한다.
- `auto_run` / `auto_close`는 FUSE 데몬이 아니라 `external_app.py`가 집행한다(**백킹 디렉터리**
  `CAAFS_DATA_ROOT`(기본 `/tmp/fuse_root`)를 10초마다 재스캔 → 신선도·전 문맥 AND 평가 → `xdg-open`,
  문맥 이탈·낡음 시 창 종료). **스캔은 백킹, 여는 경로는 마운트다**(2026-10-13 변경·우분투 확인 — 매트릭스 `H21`~`H23`, 원문 `테스트결과/10131848/`.
  `to_view_path()` 가 백킹 경로를 `CAAFS_MOUNT_DIR` 아래로 바꿔 `xdg-open` 한다. `test.sh` 가 데몬 마운트 위치와
  같은 값을 넘긴다. 그래서 열린 문서도 `deny`·`read_only`·저장 시 정책 보존(`E33`)을 탄다.
  **`CAAFS_MOUNT_DIR` 이 없으면 예전처럼 백킹으로 열고** 시작할 때 `[경고]` 한 줄을 찍는다 —
  데몬 없이 도는 `QA/autorun/` 용 폴백이다. 정책 백업·복구·스캔은 마운트에서 정책 xattr 이 숨겨지므로 백킹 그대로.
  계획 `plans/PLAN_auto_run_마운트경로_2026-10-13.md`).
  재스캔은 LibreOffice 잠금 파일(`.~lock.*`)을 건너뛴다 — `copy_hint` 가 잠금 파일에 문서 정책을 붙이면
  잠금 파일이 `auto_run` 으로 따로 열릴 수 있어서다.
  판정·열기·닫기는 `_monitor_tick()` 한 주기 함수에 있다.
  **닫을 때는 파일명으로 창을 다시 찾는다**(`find_windows_for_file()`, 2026-08-25 변경) — 열 때
  잡아둔 창 ID 를 쓰면 LibreOffice 로고 창을 닫게 되어 `.docx`/`.pptx` 가 안 닫혔다. `wmctrl -ic`
  뒤에는 반환값이 아니라 **창이 실제로 사라졌는지**를 다시 조회해 판정한다(저장 대화상자에 막히면
  `닫히지 않았다` 로그). **`pkill -f` 폴백은 없다** — LibreOffice 는 문서 여러 개를 한 프로세스가
  들고 있어 사용자 문서까지 죽는다.
  **`.pptx`/`.docx` 는 `wmctrl` 이 아니라 UNO 로 저장 후 닫는다**(2026-08-25 확인 —
  `save_and_close_libreoffice_document()`. 수정된 문서를 `wmctrl` 로 닫으면 저장 대화상자에
  막혀 안 닫히므로, 저장으로 "수정됨" 상태를 없앤 뒤 `doc.close()` 한다. 실패하면 위
  `wmctrl` 경로로 폴백하므로 UNO 가 없어도 동작은 한다).
  **저장은 `doc.store()` 가 아니라 `storeToURL` 로 백킹에 직접 한다**(2026-10-13 변경·우분투 확인 — `H22`.
  `store_document_to_backing()`. 마운트로 연 문서를 `store()` 하면 마운트에 써서, 이탈 순간 데몬이
  쓰기를 막는 경우(파일·폴더의 `deny`/`read_only` mismatch, 감지기 정지) 저장 대화상자에 걸린다.
  필터는 `doc.getArgs()` 의 열 때 필터를 그대로 쓰고 없으면 pptx/docx 기본값. 의도된 우회 —
  이탈 후 닫히기 전 문맥 밖 수정도 같이 저장된다). 닫은 뒤 백킹에 남은 `.~lock.<파일>#` 를 지운다
  (`remove_stale_lock_file()` — 폴더 `deny` 상속 중이면 LO 의 잠금 파일 삭제가 데몬에 막혀 남는다).
  **UNO 저장·닫기는 별도 스레드로 최대 15초**만 기다린다(`_save_and_close_with_timeout()`, `H23`) —
  모달 대화상자에 막혀도 감시 루프가 멈추지 않게. 파이썬은 스레드를 못 죽이므로 막힌 작업자가 살아 있는
  동안은 UNO 를 건너뛰고 `wmctrl` 로 넘긴다. 붙으려면 LibreOffice 가
  `--accept=socket,host=127.0.0.1,port=2002;urp;` 로 떠 있어야 해서 `main()` 이 시작할 때
  `start_uno_listener()` 로 선점해 두고(`--headless` 는 쓰면 안 된다 — 그 인스턴스에 붙은
  문서는 창이 안 뜬다), 닫기 직전 `ensure_uno_listener()` 가 포트에 붙어 보고 죽었으면
  다시 띄운다. `import uno` 는 **함수 안에서** 한다 — `python3-uno` 가 없는 PC 에서
  최상단 import 는 모듈 전체를 죽여 `auto_run` 과 팝업까지 못 쓰게 만든다.
  한계: 사용자가 LibreOffice 를 **먼저** 열어 두면 단일 인스턴스라 리스너가 안 붙고,
  ~~`read_only` 가 같이 걸린 파일은 `store()` 를 데몬이 막아 대화상자가 다시 뜬다.~~
  (2026-09-30 — 백킹 경로로 열므로 데몬이 `store()` 를 볼 수 없어 성립하지 않을 가능성이 높다.
  우분투에서 `read_only`+`auto_close` `.docx` 를 수정 후 이탈시켜 확인할 것)
  (2026-10-13 — 자동 닫기 저장이 `storeToURL` 로 백킹에 쓰므로 데몬에 안 막힌다. 확인은 `QA/수동_체크리스트.md` §7-5)
  ~~UNO 호출에는 타임아웃이 없다.~~ (2026-10-13 — 저장·닫기 호출은 15초 제한, 위 `H23`)
  **재스캔은 점(`.`)으로 시작하는 디렉터리를 통째로 건너뛴다**(`refresh_registry()`의
  `dirs[:] = [d for d in dirs if not d.startswith('.')]`). 숨김 폴더 안의 파일에 `auto_run`을
  걸면 조용히 무시된다 — QA 픽스처를 `.qa_*` 같은 이름으로 만들면 결함으로 오인하게 된다
  (2026-08-20 QA 픽스처를 `.autoclose_probe_$$` 로 만들었다가 실제로 겪음).

### IPC 요약

| 채널 | 종류 | 방향 |
|---|---|---|
| `/caafs_context` + `/caafs_sema` | POSIX 공유 메모리 + 이름 있는 세마포어 | aggregator가 씀 → daemon/api_server/CLI가 읽음 |
| `/tmp/aggregator_sock.sock` | Unix `SOCK_DGRAM` | 감지기들 → aggregator |
| `/tmp/caafs_ext_sock` | Unix `SOCK_DGRAM` | `caafs_daemon` → `external_app.py` (거부/읽기전용 팝업) |
| `/tmp/caafs.sock` | Unix `SOCK_DGRAM` | `caafs_daemon` → `caafs_refresh.py` (문맥 변경 시 Nautilus 자동 새로고침, 최소 3초 간격) |
| `user.cafs.policy` xattr | 백업 파일의 파일시스템 xattr | `api_server.py`/CLI가 씀, `caafs_daemon`과 `external_app.py`가 읽음 |

### 로그

`./test.sh webui` / `./test.sh run`으로 실행하면 컴포넌트별 런타임 로그가 `.webui_test/logs/*.log`에
남고(PID는 `.webui_test/pids/`), `Run_All.sh`는 로그 파일 대신 각 gnome-terminal 창에 직접 출력한다.
`caafs_daemon`은 추가로 `fuse_passthrough.c`의 `write_log()`/`log_result()`를 통해
`fuse_log.txt`에 시스템 콜 단위의 구조화된 로그를 남긴다. 위치는 `CAAFS_LOG_FILE` 환경변수로
정하고, 없으면 **데몬을 띄운 디렉터리**를 쓴다(`init_log_path()`가 `fuse_main` 진입 전에 절대
경로로 굳힌다 — libfuse가 `chdir("/")`를 하므로 상대 경로를 쓰면 `/`로 새 나간다).
`test.sh`/`Run_All.sh`/`qa_lib.sh`는 전부 `CAAFS_LOG_FILE`을 명시한다.
`external_app.py` 출력(`test.sh run` 의 "external-app" 창)은 줄마다 `[YYYY-MM-DD HH:MM:SS]` 가 붙는다
(2026-10-14 추가, 우분투 미확인 — 모듈 안 `print()` 가 시각을 붙인다. `fuse_log.txt` 와 시각으로 맞춰 보면 된다).
방 조건은 `[ROOM] 이름 IN/OUT distance=… raw=… aps=보임/전체 scan_age=…s (in<=… out>=…)` 를 **새 스캔으로 판정할 때마다**
(10초 감시 × 15초 스캔이라 10·20초 간격) 찍고, 처음 판정·안/밖 전환 줄에는 `← 전환`, 직전 스캔과 내용이 똑같으면 `same_as_prev` 가 붙는다.
`distance` 는 판정값(최근 3회 중앙값), `raw` 는 방금 스캔 하나의 값, `aps` 는 지문 AP 중 방금 스캔에 보인 수다
(2026-10-14 추가, 우분투 미확인 — `RoomJudge(on_judge=…)` 가 `info` dict 를 넘긴다. 데몬 `fuse_log.txt` 의 `[ROOM]` 은 바뀔 때만이다.
`raw` 가 튈 때 `aps` 가 줄면 AP 가 빠진 것, 그대로면 세기 변화다. `same_as_prev` 가 잦으면 갱신시각만 바뀐 중복 스캔을 의심한다.
`auto_run` 이 안 열리면 여기서 `OUT` 과 거리를 보고, 거리가 `in<=` 보다 크면 그 자리에서 방을 다시 등록하거나 범위를 넓힌다).
아직 안 열린 `auto_run` 은 **안 여는 이유가 바뀔 때마다** `[auto_run wait] <경로> — 불일치: time,network` /
`— context stale (wifi)` / `— mode:mismatch — 조건이 전부 맞아 적용 안 함` 을 찍는다(2026-10-14 추가, 우분투 미확인 —
`evaluate_policy()` 가 조건별 결과를 돌려준다. 이 줄이 아예 없으면 `external_app` 이 그 정책을 아직 못 읽은 것이다).
`./test.sh run` 은 `api_server`·`external_app` 출력을 창과 함께 `.webui_test/logs/run_api.log`·`run_external_app.log` 에
이어 쓴다(2026-10-14 추가, 우분투 미확인 — 실행마다 `===== 시각 test.sh run =====` 구분선. `python3 -u` + `tee -a`). 로그는 **실행할 때마다
새로 시작**하고 직전 것은 `fuse_log.txt.1`로 남는다. 경위는
`트러블슈팅/2026-08-18_fuse_log가_루트에_쌓인다.md`.

## 로컬 전용 폴더 (저장소에 안 올림)

`plans/`·`기타/`·`산출물/`·`전시회/`·`테스트결과/`·`트러블슈팅/`·`mem/` 은 **이 PC 에만 있고 git 에는 안 올라간다**
(2026-10-15 `.gitignore` 추가 — 제자리에 두고 추적만 끊었다. 이 파일과 문서의 해당 경로 참조는 로컬에서 그대로 맞고,
다른 PC 에서 클론하면 없다. 다시 올리려면 `.gitignore` 에서 그 줄을 지우고 `git add`).
`scenarios/` 는 2026-10-15 지웠다(실행하는 스크립트가 없었다. 원본은 `Claude/1015_1/scenarios/`).

## 프로젝트 산출물 (`산출물/`)

회사 프로젝트 형식의 단계별 산출물 17종(수행계획서·요구사항 정의서·추적표·아키텍처/상세/인터페이스/데이터/화면
설계서·테스트 계획/결과서·설치/운영/사용자 매뉴얼·보안 위협분석서·위험 관리대장·완료 보고서)이 있다
(2026-09-26 작성 — 코드 기준 요약본이며 정본은 이 파일·헤더·`QA/테스트_매트릭스.md` 등이다. 목록과 정본 관계는
`산출물/00_산출물_목록.md`). 요구사항 ID(`FR-*`/`NFR-*`)와 이슈 ID(`IS-*`)는 여기서만 쓴다.
**기능·결함 상태가 바뀌면 `03`(추적표)·`10`(결과서)·`15`(관리대장)를 같이 고친다.**
팀원·일정·승인자는 `(작성 필요)` 로 비어 있다.

## 할 일·고칠 것 (`기타/`)

**정본은 `기타/미해결_현황_2026-09-30.md` 하나다**(2026-09-30 이관 — 옛 `고칠것_우선순위.md`·`다음_할일`·
`까먹을까봐`·`아이디어_백로그`·`완성도_점검` 은 `기타/할일_원본/`, 검토 문서는 `기타/검토/` 에 동결했다.
새 항목·상태 변경은 현황 문서에만 적는다). 위쪽은 우선순위별 한 줄, 가운데는 상세, 맨 아래 부록이
끝난 것·기각·원본 위치다. 옛 번호 `#n` 은 그대로 쓰고 새 항목은 `N`n, 탐지기 확장안
(`Doc/claude/CAAFS_탐지기_확장_계획.pdf`)은 `X`n 이다. 원본 문서는 지우거나 고치지 않고 취소선·덧붙이기만 한다.
