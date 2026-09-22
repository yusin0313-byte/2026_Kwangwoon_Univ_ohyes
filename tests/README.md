# `tests/` — 자동 테스트

**빌드나 파일시스템만 있으면 돌아가는 검사**를 모아둔 폴더다. 하드웨어도, FUSE 마운트도,
사람도 필요 없다. 그래서 코드를 고칠 때마다 부담 없이 돌릴 수 있다.

```bash
make test        # 이 폴더 전부 (C + Python)
make test-c      # C 만
make test-python # Python 만
```

CI 가 없으므로 **이걸 돌리는 것은 사람이다.** 고치고 나서 한 번, 합치기 전에 한 번.

---

## 1. `QA/` 와 무엇이 다른가

나누는 기준은 "단위 vs 통합" 이 **아니다.** **무엇이 있어야 돌릴 수 있는가**다.

```
        필요한 것이 적다 ←───────────────────────────→ 많다

  L0            L1              L2            L3         L4
  ┌───────────┬───────────┬─────────────┬──────────┬──────────┐
  │ 빌드만    │ + 파일    │ + FUSE      │ + X11    │ + 하드   │
  │           │   시스템  │   마운트    │   GUI앱  │   웨어·사람 │
  └───────────┴───────────┴─────────────┴──────────┴──────────┘
       └────── tests/ ──────┘  └──────────── QA/ ────────────┘
```

그래서 `test_fuse_integration.c` 처럼 **실제 xattr 을 쓰는 것도 여기 있다** — 마운트가
필요 없기 때문이다. 반대로 마운트가 필요한 순간 `QA/e2e/` 로 간다.

**`QA/run_qa.sh` 가 내부에서 `make test` 를 부른다.** 여기 있는 것을 `QA/` 에서 다시
구현하지 말 것.

각 파일 머리에 다음이 적혀 있다 — 목록을 문서에 적으면 파일이 늘 때마다 낡으므로,
**파일이 자기 자신을 설명하게** 해둔 것이다.

```c
 * QA-LEVEL:  L0            어떤 환경이 필요한가
 * QA-WHAT:   무엇을 보는가
 * QA-NEEDS:  빌드만
 * QA-RUN:    make test-c
 * QA-COVERS: D1~D8·D16·D17   매트릭스의 어느 항목을 덮는가
```

---

## 2. 폴더 구조

```
tests/
├── README.md                    ← 지금 이 파일
├── test_api_server.py           Flask API — 정책 CRUD·탐색·미리보기·문맥       (L0)
├── test_external_app.py         auto_run/auto_close·문맥 매칭·창 종료          (L0)
└── c/
    ├── README.md                  C 테스트 상세
    ├── Makefile                   네 개를 각각 컴파일·실행
    ├── test_fuse_policy.c       ✅ 정책 문자열 파싱과 6축 판정                 (L0)
    ├── test_policy_edge.c       ✅ 파서의 경계값·실패 모드 (KNOWN-FAIL 집계)   (L0)
    ├── test_detectors.c         ✅ 감지기의 순수 로직                          (L0)
    └── test_fuse_integration.c  ✅ 실제 xattr 로 상속·우선순위·콜백 차단        (L1)
```

---

## 3. 무엇을 어느 층에서 보는가

CAAFS 는 **정책 문자열 → 판정 → 집행** 순으로 흐른다. 테스트도 그 순서로 나뉜다.

```
  정책 문자열 "r|9|18|wifi|…|deny"
        │
        ▼  파싱·판정              ← test_fuse_policy.c      (정상 입력)
   policy_eval_line_at()          ← test_policy_edge.c      (깨진 입력·경계값)
        │
        ▼  노드·조상 탐색          ← test_fuse_integration.c (실제 xattr)
   evaluate_policy_node()
   resolve_policy()
        │
        ▼  콜백에서 집행           ← test_fuse_integration.c (직접 호출)
   caf_open / caf_write / …       ← QA/e2e/                 (실제 마운트)

  ─────────────────────────────────────────────────────────
  문맥 수집   detector → aggregator  ← test_detectors.c (순수 로직만)
  바깥 집행   external_app.py        ← test_external_app.py
  화면·API    api_server.py          ← test_api_server.py
```

---

## 4. 파일별 역할

### `test_fuse_policy.c` — 판정의 본체

`policy_eval_line()` / `policy_eval_line_at()` 에 정책 한 줄과 가짜 문맥을 주고 결과를 본다.
시간·요일 범위, 6축 조건 AND, `X`(무제약), 액션 4종과 옵션, `mode:mismatch`, 하위호환 포맷,
그리고 **문맥 신선도 관문**까지.

문맥은 `sample_context()` 가 만든다. **이 픽스처는 갱신시각을 반드시 채워야 한다** —
판정기가 조건을 보기 전에 신선도부터 보기 때문에, 시각이 `0` 이면 "감지기가 한 번도 안 떴다"
로 쳐서 전부 차단으로 빠진다. `mark_context_fresh()` 가 그 일을 한다.

### `test_policy_edge.c` — 깨진 입력

같은 파서에 **일부러 잘못된 것**을 넣는다. 빈 필드로 자리가 밀리는 경우, 지원하지 않는
필드 수, 버퍼를 넘는 길이, 끝이 열린 시간 범위.

**여기서는 `assert` 를 쓰지 않는다.** 대부분 이미 알려진 결함이라, 올바른 동작을 단정하면
`make test` 가 매번 죽고 결국 아무도 안 돌리게 된다. 대신 집계한다 — 결함이면 `KNOWN-FAIL`,
누가 고쳤으면 `★ FIXED`, 예상 밖이면 `FAIL`. **`FAIL 0` 이면 통과다.**

### `test_fuse_integration.c` — 실제 파일에 붙여서

임시 디렉터리를 만들고 진짜 `user.cafs.policy` xattr 을 써서, 데몬 함수를 직접 호출한다.
폴더 정책 상속, 가장 가까운 노드 우선, 같은 노드 안의 위험도 비교, `deny+hide` 목록 처리,
읽기 전용 부모 아래에서 변경 콜백이 막히는지.

마운트는 필요 없다. **데몬 소스를 통째로 컴파일해 링크**하기 때문이다(3절 빌드 구조 참조).

### `test_detectors.c` — 하드웨어 없이 되는 것만

`/proc` PID 필터, 신호 세기 정렬, BlueZ D-Bus 경로에서 MAC 뽑기, 장치 중복 판정,
기본 라우트 파싱. **D-Bus·`wpa_cli`·`libudev` 를 실제로 부르는 부분은 대상이 아니다** —
그건 `QA/수동_체크리스트.md` 로 간다.

### `test_api_server.py` — 백엔드

5개 클래스로 나뉜다.

| 클래스 | 보는 것 |
|---|---|
| `AutoClosePolicyTests` | 정책 직렬화·파싱, `option`/`weekdays`/`mode:` 처리 |
| `RuleIdUniquenessTests` | 같은 `rule_id` 로 덮어쓸 때의 거동 |
| `PriorityPreviewTests` | "지금 이기는 정책" 미리보기 |
| `ServerFileBrowserTests` | 파일 탐색, 루트 밖 경로 순회 차단 |
| `PolicyApiRouteTests` | `GET/POST/DELETE /api/policy` 응답과 오류 |

### `test_external_app.py` — 바깥 집행

| 클래스 | 보는 것 |
|---|---|
| `OptionalTkinterTests` | `tkinter` 없는 환경에서도 모듈이 뜨는가 |
| `ContextRegistryRefreshTests` | 마운트 재스캔, 나중에 추가된 정책 발견 |
| `ContextMatchingTests` | 6축 AND 평가, `mode`/`weekdays` |
| `AutoCloseWindowTests` | 창 찾기·종료 판정 |
| `FetchContextTests` | 문맥 API 오류·타임아웃 처리 |

---

## 5. 빌드 구조 (`tests/c/Makefile`)

네 개를 각각 따로 컴파일한다. **둘은 데몬 구현을 통째로 끌어온다.**

```
test_fuse_policy       ← test_fuse_policy.c      + src/policy_eval.c
test_detectors         ← test_detectors.c                              (자족적)
test_fuse_integration  ← test_fuse_integration.c + src/policy_eval.c   + fuse3·pthread·rt
test_policy_edge       ← test_policy_edge.c      + src/policy_eval.c   + fuse3·pthread·rt
                          └─ 내부에서 src/fuse_passthrough.c 를 #include 한다
```

`-Werror` 가 켜져 있어 **경고 하나에도 빌드가 멈춘다.** 그리고 뒤의 둘에는
`-D_GNU_SOURCE` 가 필요하다 — 테스트 파일이 시스템 헤더를 먼저 include 하므로
`fuse_passthrough.c` 상단의 `#define _GNU_SOURCE` 는 이미 늦고, 빠지면
`copy_file_range(2)` 가 암시적 선언이 되어 `-Werror` 에 걸린다.

---

## 6. 결과 읽는 법

| 대상 | 통과 | 실패 |
|---|---|---|
| C | `PASS: ...` | `Assertion ... failed` + `Aborted` |
| Python | 마지막 줄 `OK` | `FAILED (failures=N)` |
| 전체 | `echo $?` 가 `0` | `0` 이 아님 |

`test_policy_edge` 만 다르다 — `KNOWN-FAIL` 은 종료 코드에 영향을 주지 않는다.
**`FAIL 0` 이면 통과**이고, `★ FIXED` 가 뜨면 누가 고쳤다는 뜻이니 그 자리에서
집계를 걷고 `QA/테스트_매트릭스.md` 를 갱신한다.

---

## 7. 규칙

1. **기능을 추가하면 `QA/테스트_매트릭스.md` 에 항목을 추가한다.** 매트릭스에 없는 기능은
   아무도 회귀를 봐주지 않는다.
2. **새 검사 파일에는 머리 주석 다섯 줄을 단다.** 목록을 문서에 적지 않기로 한 이유가 이것이다.
3. **마운트·GUI·하드웨어가 필요해지면 여기가 아니라 `QA/` 다.**
4. 실행은 사람이 한다 (`CLAUDE.md` 규칙 2).

---

## 그 밖에

- 마운트가 필요한 검증 → `QA/README.md`
- 사람이 눈으로 봐야 하는 것 → `QA/수동_체크리스트.md` (정본)
- 헤드리스로 웹 UI 만 띄워보기 → `./test.sh webui` … `./test.sh stop`
- 하드웨어 없이 문맥 만들기 → `QA/tools/fake_context.py`
  (WiFi 동글·USB 없이 조건부 정책을 검증할 수 있다)
