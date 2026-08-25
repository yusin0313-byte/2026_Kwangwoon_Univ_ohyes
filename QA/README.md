# QA

> **검사 파일은 머리 주석에 `QA-LEVEL:` / `QA-WHAT:` / `QA-NEEDS:` / `QA-RUN:` 을 적어 둔다.**
> 열어보면 그 파일이 무엇이고 언제 돌리는지 바로 나온다.
> `tests/` 는 대체로 L0~L1(빌드·파일시스템만), `QA/` 는 L2~L4(마운트·GUI·하드웨어)다.

여러 사람이 프로젝트를 고쳐도 **기존 기능이 여전히 동작하는지** 확인하기 위한 폴더다.

> **명령만 알면 되면 [`확인하는_법.md`](확인하는_법.md) 한 장이면 된다.**
> 92 개를 덮는 명령 세 개와, 검사가 없는 15 개를 손으로 보는 법이 적혀 있다.

> **Phase 1~4 전부 완료. Ubuntu 실행 검증 완료** (2026-08-14, Linux 6.8.0 x86_64).
> `make qa` → 빌드 PASS / 단위 테스트 PASS(C 3파일, Python 56개) /
> E2E **PASS 66 · FAIL 0 · KNOWN-FAIL 1**(F-1).
>
> 그 뒤 늘어난 것 — `tests/c/test_policy_edge.c`(2026-08-23 신설, 단독 실행 **FAIL 0**
> 확인. C 는 이제 **4파일**)와 `QA/autorun/`(2026-08-22 신설, 별도 실행).
> **`make qa` 전체를 다시 돌린 실측치는 2026-08-14 것이 마지막이다.**

---

## 1. 명령 한눈에

```bash
make test          # 단위 테스트만 (가장 빠름, 수십 초)
make qa            # 빌드 + 단위 테스트 + e2e     → QA/.last_report.md
make qa-e2e        # e2e 만
make qa-list       # 테스트 대상 커버리지 요약
make qa-manual     # 수동 QA 진행 도우미 (대화형) → QA/.last_manual_report.md
make qa-autorun    # auto_run/auto_close 13조건 (X11 필요) → QA/.last_autorun.md
```

`make` 타겟이 없는 것 — 직접 부른다.

```bash
bash QA/autorun/fixtures.sh     # qa-autorun 에 쓸 시험 문서 생성 (한 번만, 선행)
```

`make` 없이 직접 부를 때:

```bash
bash QA/run_qa.sh [all|unit|e2e|--list]      # 기본값 all
bash QA/manual_qa.sh [--from N] [--no-stack]
```

> **`--from 3` 이상으로 들어갈 때는 스택을 직접 띄워야 한다.** 스택 기동은 §2 안에 있어서
> §2 를 건너뛰면 아무것도 안 뜬다. `--no-stack` 은 "이미 띄워뒀다" 는 뜻이지
> "안 띄워도 된다" 가 아니다.
>
> ```bash
> ./test.sh webui
> bash QA/manual_qa.sh --from 3 --no-stack
> ./test.sh stop                              # 직접 내린다
> ```
>
> 안 띄우고 들어가면 §3 은 묻지 않고 SKIP 한다.

부분 재현:

```bash
bash QA/e2e/02_wifi_deny_hide.sh --only 3    # 시나리오 안의 케이스 하나만
bash QA/manual_qa.sh --from 5                # 수동 QA 를 §5 부터
```

## 2. 언제 무엇을 돌리나

| 상황 | 할 것 | 시간 |
|---|---|---|
| 코드를 고쳤다 | `make test` | 수십 초 |
| PR을 올리기 전 | `make qa` | 수 분 |
| **팀원 작업을 합쳤다** | `make qa` → `QA/.last_report.md` 확인 | 수 분 |
| **auto_run/auto_close 를 고쳤다** | `make qa-autorun` (X11 필요) | 15분 |
| 발표 리허설 | 위 + `QA/수동_체크리스트.md` 전부 | 30분~1시간 |
| 새 기능을 추가했다 | **`QA/테스트_매트릭스.md`에 항목 추가** | — |

CI가 없으므로 **사람이 실행하고 결과를 확인하는** 흐름이다.

```
1. pull / merge                      (사람)
2. make qa                           (사람)
3. QA/.last_report.md 확인           ← 실패가 있으면 재현 명령과 관련 소스 위치가 적혀 있다
4. 필요하면 리포트 내용을 붙여넣어 원인 분석·수정 요청
```

`.last_report.md`는 커밋 대상이 아니다(`.gitignore`).

## 3. 결과 읽는 법

| 대상 | 통과 | 실패 |
|---|---|---|
| C 테스트 | `PASS: ...` 출력 | `Assertion ... failed` + `Aborted` |
| Python 테스트 | 마지막 줄이 `OK` | `FAILED (failures=N)` |
| 전체 | `echo $?` 가 `0` | `0`이 아님 |

알려진 결함은 `~ KNOWN-FAIL`로 집계된다. **종료 코드에 영향을 주지 않으므로 `FAIL 0`이면
통과다.** 누가 고치면 `★ FIXED`로 알려준다.

## 4. 문맥 주입기 — 하드웨어 없이 문맥 만들기

WiFi 동글·블루투스 기기·USB 없이 문맥을 만들어낸다. **시연 리허설에도 쓸 수 있다.**

```bash
# aggregator 를 끈 상태에서
python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF
python3 QA/tools/fake_context.py --device block:SanDisk_Ultra:SN0001:sdb1
python3 QA/tools/fake_context.py --clear      # 문맥 이탈
python3 QA/tools/fake_context.py --show       # 현재 값 확인
```

> **`context_aggregator`와 동시에 띄우면 안 된다.** 둘 다 공유 메모리 writer라 서로
> 덮어쓴다. `run_qa.sh`가 사전 점검에서 막는다.

옵션 전체는 `QA/tools/README.md`.

## 5. 지금 상태

`테스트_매트릭스.md` 기준.

```
전체 107 항목                             (2026-08-25 기준)
  ✅ 자동 검증됨      48  (45%)
  🟥 결함 상시 감시   10  ← auto_close 5 + 파서 경계 4 + E14(F-1, **다음 실행에서 ★FIXED 예상**)
  🟡 부분·간접 검증    5
  🔶 반자동            8
  🔴 수동 (불가피)    21
  ⬜ 아무도 안 봄     15  ← 사각지대. `사각지대.md` 참조
```

**⬜ 는 17 → 13 → 10 → 14 로 움직였다**(전부 2026-08-23).
기록이 낡았던 4개(`K4`·`K2`·`E17`·`I2`)를 정정해 13, `tests/c/test_policy_edge.c` 가
`D9`·`D10`·`D11`·`E6` 를 감시 아래로 넣어 10, 그리고 결함 목록에만 있고 매트릭스에는
항목조차 없던 넷(F-3·F-5·F-7·F-8)을 `E20`~`E23` 으로 편입해 14 가 됐다.
**마지막 증가는 구멍이 생긴 게 아니라 목록이 실제와 맞춰진 것이다.**

**🟥 가 1 → 10 으로 늘어난 것도 결함이 생겨서가 아니라 감시가 붙어서다.**
그 전엔 결함이 있는데 아무도 안 보고 있었다.

**⬜ 중 위험도가 높은 것은 없다**(2026-08-25 확인). 게이트가 없다고 적혀 있던 항목들이
실제로는 전부 들어와 있었다 — `E13`·`E15` 는 2026-08-14 에, `E14`·`E21`·`E22`·`E23` 은
2026-08-24 팀원 코드 이식분에서.

> **그런데 ⬜ 는 오히려 14 → 15 로 늘었다.** 고쳐진 것과 **누가 보는 것**은 다르고,
> 새 콜백 `copy_file_range` 가 `E24` 로 들어왔기 때문이다.
> 같은 일(수정이 문서에 전파되지 않음)이 08-24 와 08-25 에 **연달아 두 번** 일어났다 —
> 어서션이 있었으면 `★ FIXED` 로 튀어나왔을 일이다.
> **`E12`·`E13`·`E15`·`E21`~`E23` 에 2~3시간이면 감시가 붙는다. 지금 가장 먼저 할 일이다.**

자세한 결함 내역은 `QA/autorun/결과_및_다음단계.md`(auto_close)와
매트릭스 하단의 사각지대 절을 본다.

---

# 참고

여기부터는 필요할 때만 보면 된다.

## 파일 구성

```
QA/
├── README.md               ← 지금 이 파일. 진입점
├── 테스트_매트릭스.md       무엇을 테스트해야 하는가 (107개 항목 전수 목록)
├── 수동_체크리스트.md       사람이 직접 확인해야 하는 것 (정본)
├── 확인하는_법.md          ← **명령만 알면 될 때. 92개 + 손으로 보는 15개**
├── 사각지대.md              아무도 안 보는 15개만 모은 것 + 닫는 순서
├── tools/
│   ├── README.md             도구 사용법
│   ├── fake_context.py     ✅ 하드웨어 없이 문맥 주입
│   └── qa_lib.sh           ✅ e2e 공통 함수 (assert, 마운트, 집계)
├── e2e/
│   ├── README.md             시나리오 목록·결과 읽는 법
│   └── 01~07_*.sh          ✅ 시나리오별 자동 검증
├── autorun/                ← auto_run/auto_close 전용 (2026-08-22 신설)
│   ├── README.md             축·회차·판정 방식
│   ├── 결과_및_다음단계.md  ← **실측 결과. 여기부터 읽는다**
│   ├── fixtures.sh         ✅ 시험 문서 생성 (docx/pptx/pdf/txt)
│   └── run.sh              ✅ 13조건 실행 + 리포트  → QA/.last_autorun.md
├── run_qa.sh               ✅ 전체 실행 + 요약 리포트      (make qa)
└── manual_qa.sh            ✅ 수동 QA 진행 도우미 (대화형) (make qa-manual)
```

구축 계획은 `plans/PLAN_QA체계구축_2026-08-11.md`.

## `tests/`와 무엇이 다른가

**대체 관계가 아니다. 층이 다르다.**

| | `tests/` | `QA/` |
|---|---|---|
| 무엇 | 단위·통합 자동 테스트 | 전체 QA 체계 |
| 방식 | 함수를 직접 호출 | 실제로 띄워서 확인 |
| 필요한 것 | 없음 (빌드만) | FUSE 마운트 (`sudo` 불필요) |
| 실행 | `make test` | `bash QA/run_qa.sh` |
| 걸리는 시간 | 수십 초 | 수 분 |

`QA/run_qa.sh`는 내부에서 `make test`를 호출한다. **중복 구현하지 않는다.**

## 규칙

1. **기능을 추가하면 `테스트_매트릭스.md`에 항목을 추가한다.** 매트릭스에 없는 기능은
   아무도 회귀를 확인해주지 않는다.
2. **자동화할 수 없는 것은 자동화하지 않는다.** 하드웨어(WiFi/BT/USB), 화면 표시,
   실제 앱 창 동작은 `수동_체크리스트.md`에 남긴다.
3. **알려진 결함은 `KNOWN-FAIL`로 표시한다.** 지우지 말고 남긴다 — 나중에 통과로 바뀌면
   누군가 고쳤다는 신호다.
4. 프로젝트 실행 명령은 사람이 직접 실행한다 (`CLAUDE.md` 규칙 2).

## ID 읽는 법

`D4`, `E11` 같은 ID는 **그룹 문자 + 번호**다.

| 문자 | 그룹 |
|---|---|
| A | 공유 계약 (헤더 ↔ Python 미러) |
| B | `context_aggregator` |
| C | detector 5종 |
| D | `policy_eval.c` — 정책 판정 코어 |
| E | `fuse_passthrough.c` |
| F | `api_server.py` |
| G | frontend |
| H | `external_app.py` |
| I | `caafs_refresh.py` |
| J | `cli_configurator.py` |
| K | IPC 통합 경로 |
| L | 빌드·환경 스크립트 |
| M | 시나리오 E2E |

각 ID의 이름과 검증 방법은 `테스트_매트릭스.md` 본문에 있다.
