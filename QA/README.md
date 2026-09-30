# QA

여러 사람이 프로젝트를 고쳐도 **기존 기능이 여전히 동작하는지** 확인하기 위한 폴더다.

`tests/` 와 `QA/` 는 **무엇이 필요한가**로 나뉜다 — `tests/` 는 빌드·파일시스템만 있으면
되는 것(L0~L1), `QA/` 는 마운트·GUI·하드웨어가 필요한 것(L2~L4)이다.
검사 파일 머리 주석에 `QA-LEVEL:` / `QA-WHAT:` / `QA-NEEDS:` / `QA-RUN:` 이 적혀 있으니
열어보면 그 파일이 무엇이고 언제 돌리는지 바로 나온다.

> **명령만 알면 되면 [`확인하는_법.md`](확인하는_법.md) 한 장이면 된다.**
> **`make` 타겟이 각각 뭘 하는지는 [`명령어_설명.md`](명령어_설명.md).**

---

## 1. 명령

```bash
make test          # 단위 테스트만                수십 초
make qa            # 빌드 + 단위 + e2e            수 분    → QA/.last_report.md
make qa-e2e        # e2e 만
make qa-list       # 테스트 대상 커버리지 요약
make qa-manual     # 수동 QA 도우미 (대화형)      30분~    → QA/.last_manual_report.md
make qa-autorun    # auto_run/auto_close 15조건   35~45분  → QA/.last_autorun.md  (X11 필요)
```

`make` 타겟이 없는 것, 부분 재현:

```bash
bash QA/autorun/fixtures.sh                  # qa-autorun 용 시험 문서 (한 번만, 선행)
bash QA/run_qa.sh [all|unit|e2e|--list]      # 기본값 all
bash QA/e2e/02_wifi_deny_hide.sh --only 3    # 시나리오 안의 케이스 하나만
bash QA/autorun/run.sh --only 3,10           # 회차 하나만
bash QA/manual_qa.sh --from 5                # 수동 QA 를 §5 부터
```

> **`manual_qa.sh --from 3` 이상으로 들어갈 때는 스택을 직접 띄운다.** 스택 기동이 §2 안에
> 있어서 건너뛰면 아무것도 안 뜨고 §3 이 조용히 SKIP 된다. `--no-stack` 은 "이미 띄워뒀다"
> 는 뜻이지 "안 띄워도 된다" 가 아니다.
>
> ```bash
> ./test.sh webui
> bash QA/manual_qa.sh --from 3 --no-stack
> ./test.sh stop
> ```

## 2. 언제 무엇을 돌리나

| 상황 | 할 것 | 시간 |
|---|---|---|
| 코드를 고쳤다 | `make test` | 수십 초 |
| PR을 올리기 전 / 팀원 작업을 합쳤다 | `make qa` → `QA/.last_report.md` 확인 | 수 분 |
| `auto_run`/`auto_close` 를 고쳤다 | `make qa-autorun` (X11 필요) | 35~45분 |
| 발표 리허설 | 위 + `QA/수동_체크리스트.md` 전부 | 30분~1시간 |
| 새 기능을 추가했다 | **`QA/테스트_매트릭스.md`에 항목 추가** | — |

CI가 없으므로 **사람이 실행하고 결과를 확인하는** 흐름이다. 실패하면
`.last_report.md` 에 재현 명령과 관련 소스 위치가 같이 적힌다
(커밋 대상 아님 — `.gitignore`).

## 3. 결과 읽는 법

| 대상 | 통과 | 실패 |
|---|---|---|
| C 테스트 | `PASS: ...` | `Assertion ... failed` + `Aborted` |
| Python 테스트 | 마지막 줄 `OK` | `FAILED (failures=N)` |
| 전체 | `echo $?` 가 `0` | `0`이 아님 |

알려진 결함은 `~ KNOWN-FAIL` 로 집계되며 종료 코드에 영향을 주지 않는다.
**`FAIL 0` 이면 통과다.** 누가 고치면 `★ FIXED` 로 뜨고, 그때 해당 스크립트의
`qa_known_fail` 래퍼를 벗기고 매트릭스 상태를 갱신한다.

## 4. 문맥 주입기 — 하드웨어 없이 문맥 만들기

WiFi 동글·블루투스 기기·USB 없이 문맥을 만든다. **시연 리허설에도 쓸 수 있다.**

```bash
python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF
python3 QA/tools/fake_context.py --device block:SanDisk_Ultra:SN0001:sdb1
python3 QA/tools/fake_context.py --clear      # 문맥 이탈
python3 QA/tools/fake_context.py --show       # 현재 값 확인
```

> **`context_aggregator` 와 동시에 띄우면 안 된다.** 둘 다 공유 메모리 writer 라 서로
> 덮어쓴다. `run_qa.sh` 가 사전 점검에서 막는다.

옵션 전체는 `QA/tools/README.md`.

## 5. 지금 상태

`테스트_매트릭스.md` 기준.

```
전체 124 항목                             (2026-09-20 기준)
  ✅ 자동 검증됨      70  (56%)
  🟥 고쳐야 할 결함    1  ← H13(저장 대화상자)
  🔒 범위 밖·안 고침   6  ← D9 · D10 · D11 · D12 · J1(CLI legacy) · E24(도달 불가)
  🟡 부분·간접 검증    5
  🔶 반자동            9
  🔴 수동             23
  ⬜ 아무도 안 봄     10  ← 사각지대
```

- (2026-09-20 — **문맥 갱신시간 초과 차단 7항목 등록(116 → 123) 후 같은 날 `C2-1` 을
  더해 124.** `D16`·`D17` 은 `test_fuse_policy.c` 에 어서션이 붙어 ✅ 로 올라갔고,
  `사각지대.md` 는 `E26`·`F10`·`H19` 를 받아 **7 → 10** 으로 맞춰 두었다.
  `C2-1` 은 `wifi_detector` 의 스캔 실패 재시도이며 `QA/tools/fake_wpa_cli.sh` 로 확인한다)

- (2026-09-20 실측 — **`make qa` 전 항목 통과.** 빌드 PASS / 단위 PASS(C 4파일 ·
  Python 95) / e2e **PASS 69 · FAIL 0**. 신선도 관문이 들어온 뒤 픽스처 셋
  (`test_fuse_policy.c` · `test_policy_edge.c` · `fake_context.py`)을 고쳐 복구한 결과다)

- (2026-09-20 재실행 — **`read` 캐시가 신선도를 보도록 고친 뒤 `make qa` PASS 69 / FAIL 0.**
  열어 둔 fd 차단도 손으로 확인했다(`Doc/claude/read_판정_캐시.md` §5).
  **이 네 파일을 고칠 때는 `make clean` 과 `make -C tests/c clean` 을 먼저 할 것** —
  두 Makefile 다 헤더 의존성이 없어 그냥 돌리면 옛 오브젝트로 통과한다.
  같은 실측에서 `E27`(페이지 캐시가 `read` 판정을 우회)이 드러났다)

- (2026-08-27 실측 — **`make qa` 전 항목 통과.** 빌드 PASS / 단위 PASS(C 4파일 · Python 59) /
  e2e **PASS 69 · FAIL 0 · KNOWN-FAIL 0**. 2026-08-14 이후 처음으로 초록불이며, 그 사이
  늘어난 `test_policy_edge`·복사 승계·분 단위 시간 조건이 전부 포함된 수치다.)
- (2026-08-27 — **시간 조건이 분 단위가 됐다.** 정책 값은 `H` 또는 `H:M` 이고 **분을 안 적으면
  00분**이다. 웹 UI 는 시·분 4칸. **실제 시각으로 한 번 확인하는 법은 `확인하는_법.md`.**)
  (2026-08-27 실사용 확인 — `1:55~1:56` 짜리 `auto_run` 정책이 **1:57 에 풀려** 수정한
  `.pptx` 가 UNO 저장 후 닫혔다. 분 단위 판정과 `auto_close` 가 함께 도는 것을 확인한 것이다.)
- (2026-08-26 — **복사 승계 신설**(`E25`). 마운트 안에서 `cp`/붙여넣기 하면 사본에 원본 정책이
  붙는다. 정책 파일을 읽은 직후 5초 안에 만든 **무관한 새 파일에도 붙는 오탐이 남아 있다**
  — `plans/PLAN_복사시_정책승계_2026-08-26.md` 4-2 를 넣으면 걸러진다.)
- (2026-08-26 — `E14`(F-1) `★ FIXED` 확인. `07` 케이스 6 의 `qa_known_fail` 래퍼를 벗기고
  매트릭스를 ✅ 로 올렸다. 되돌아가면 이제 그 자리에서 FAIL 로 잡힌다.)
- (2026-08-26 실측 — `H16`·`H17`(UNO 저장 후 닫기) **PASS**. `autorun` 회차 14·15 가 둘 다 통과했다.
  `autorun` 은 이제 **전 15회차 실측 완료**다.)
- (2026-08-25 확인 — `E12`·`E13`·`E15`·`E21`~`E23` 은 코드가 이미 고쳐졌지만 상태 기호는
  ⬜·🟥 그대로다. 고쳐진 것과 **누가 보는 것**은 다르다. **어서션을 붙이는 데 2~3시간이면
  되고, 지금 가장 먼저 할 일이다.**)
- ~~(2026-09-14 — `E12` 는 어서션이 있어 ✅ 로 올라갔고, `E13` 도 어서션을 붙였다.
  **아직 실행 전이라 기호는 ⬜ 다.**)~~ (2026-09-17 — 실행했다. `E13`·`E15`·`E21`~`E23` 이
  ⬜ → ✅, `make test-c` 전부 PASS. 원문 `테스트결과/09170008/`)

`⬜` 중 위험도가 높은 것은 없다(2026-08-25 확인). 자세한 결함 내역은
`QA/autorun/결과_및_다음단계.md`(auto_close)와 `QA/사각지대.md`.

---

# 참고

여기부터는 필요할 때만 본다.

## 어떻게 짜여 있나

`run_qa.sh` 하나가 진입점이고, 단위 테스트는 **직접 구현하지 않고 `make test` 를 부른다.**

```
  make qa
     │
     ▼
  QA/run_qa.sh ─── 사전 점검 ── aggregator 와 fake_context 동시 기동 금지
     │                          (둘 다 공유 메모리 writer 라 서로 덮어쓴다)
     ├─→ 빌드            make · make -C detector
     ├─→ 단위            make test            → tests/ 에 위임
     └─→ e2e             QA/e2e/01~07_*.sh
              │
              ├── qa_lib.sh        마운트·정리·assert·집계 (공통 함수)
              └── fake_context.py  하드웨어 없이 문맥 주입
              │
              ▼
        QA/.last_report.md      실패 시 재현 명령과 소스 위치까지

  make qa-autorun ─→ QA/autorun/run.sh  15회차          → QA/.last_autorun.md  (X11)
  make qa-manual  ─→ QA/manual_qa.sh    사람이 p/f/h/s  → QA/.last_manual_report.md
```

e2e 한 편의 뼈대는 전부 같다. `qa_lib.sh` 가 그 뼈대를 쥐고 있다.

```
qa_init      이름·제목 등록, --only 처리
qa_setup     mktemp -d 로 마운트 지점, /tmp/fuse_root/.qa_<PID>/ 에 백킹,
             데몬 기동 (sudo 없이 — 사용자 권한이면 allow_other 가 불필요)
qa_context   fake_context.py 로 문맥 주입
qa_mkfile / qa_set_policy      시험 파일과 정책
qa_assert_visible / _hidden / _readable / _denied / _write_denied / …
qa_known_fail                  알려진 결함은 KNOWN-FAIL 로 집계
qa_report    PASS/FAIL/KNOWN-FAIL 합산
qa_teardown  trap 으로 항상 정리 (언마운트·임시 디렉터리 삭제)
```

**정리는 `trap` 이 보장한다** — 중간에 실패해도 마운트가 남지 않는다.

## 파일 구성

```
QA/
├── README.md               ← 지금 이 파일. 진입점
├── 명령어_설명.md          ← **make 타겟이 각각 뭘 하는지**
├── 확인하는_법.md          ← **명령만 알면 될 때. 96개 + 손으로 보는 15개**
├── 테스트_매트릭스.md       무엇을 테스트해야 하는가 (124개 항목 전수 목록)
├── 수동_체크리스트.md       사람이 직접 확인해야 하는 것 (정본)
├── 사각지대.md              아무도 안 보는 것만 모은 것 + 닫는 순서
├── .gitignore               실행 산출물(.last_*.md · .artifacts/)은 커밋 안 한다
├── tools/
│   ├── README.md             도구 사용법
│   ├── fake_context.py     ✅ 하드웨어 없이 문맥 주입
│   ├── fake_wpa_cli.sh     ✅ WiFi 스캔 실패 주입 (PATH 가로채기)
│   └── qa_lib.sh           ✅ e2e 공통 함수 (assert, 마운트, 집계)
├── e2e/
│   ├── README.md             시나리오 목록·결과 읽는 법
│   └── 01~07_*.sh          ✅ 시나리오별 자동 검증
├── autorun/                  auto_run/auto_close 전용
│   ├── README.md             축·회차·판정 방식
│   ├── 결과_및_다음단계.md  ← **실측 결과. 여기부터 읽는다**
│   ├── fixtures.sh         ✅ 시험 문서 생성 (docx/pptx/pdf/txt)
│   └── run.sh              ✅ 15회차 실행 + 리포트  → QA/.last_autorun.md
├── run_qa.sh               ✅ 전체 실행 + 요약 리포트      (make qa)
└── manual_qa.sh            ✅ 수동 QA 진행 도우미 (대화형) (make qa-manual)
```

구축 계획은 `plans/PLAN_QA체계구축_2026-08-11.md`.

## `tests/` 와 무엇이 다른가

**대체 관계가 아니다. 층이 다르다.**

| | `tests/` | `QA/` |
|---|---|---|
| 무엇 | 단위·통합 자동 테스트 | 전체 QA 체계 |
| 방식 | 함수를 직접 호출 | 실제로 띄워서 확인 |
| 필요한 것 | 없음 (빌드만) | FUSE 마운트 (`sudo` 불필요) |
| 실행 | `make test` | `bash QA/run_qa.sh` |
| 시간 | 수십 초 | 수 분 |

`QA/run_qa.sh` 는 내부에서 `make test` 를 호출한다. **중복 구현하지 않는다.**

## 규칙

1. **기능을 추가하면 `테스트_매트릭스.md` 에 항목을 추가한다.** 매트릭스에 없는 기능은
   아무도 회귀를 확인해주지 않는다.
2. **자동화할 수 없는 것은 자동화하지 않는다.** 하드웨어(WiFi/BT/USB), 화면 표시,
   실제 앱 창 동작은 `수동_체크리스트.md` 에 남긴다.
3. **알려진 결함은 `KNOWN-FAIL` 로 표시한다.** 지우지 말고 남긴다 — 통과로 바뀌면
   누군가 고쳤다는 신호다.
4. 프로젝트 실행 명령은 사람이 직접 실행한다 (`CLAUDE.md` 규칙 2).

## ID 읽는 법

`D4`, `E11` 같은 ID는 **그룹 문자 + 번호**다.

| 문자 | 그룹 | 문자 | 그룹 |
|---|---|---|---|
| A | 공유 계약 (헤더 ↔ Python 미러) | H | `external_app.py` |
| B | `context_aggregator` | I | `caafs_refresh.py` |
| C | detector 5종 | J | `cli_configurator.py` |
| D | `policy_eval.c` — 정책 판정 코어 | K | IPC 통합 경로 |
| E | `fuse_passthrough.c` | L | 빌드·환경 스크립트 |
| F | `api_server.py` | M | 시나리오 E2E |
| G | frontend | | |

각 ID의 이름과 검증 방법은 `테스트_매트릭스.md` 본문에 있다.
