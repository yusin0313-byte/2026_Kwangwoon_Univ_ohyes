# `tests/c/` — C 자동 테스트

명세용 껍데기가 아니라 **FUSE 데몬과 감지기가 실제로 쓰는 코드를 그대로 컴파일해 실행**한다.
마운트도 하드웨어도 필요 없다.

```bash
make -C tests/c test     # 이 폴더만
make test-c              # 저장소 루트에서 같은 것
make test                # + Python 테스트
```

`make test` 는 먼저 `caafs_daemon` 까지 컴파일하므로 **FUSE 소스 자체의 빌드 오류도 같이
걸린다.**

---

## 파일 구성

```
tests/c/
├── README.md                    ← 지금 이 파일
├── Makefile                       네 개를 각각 컴파일·실행
├── test_fuse_policy.c           정책 판정 — 정상 입력      (L0)
├── test_policy_edge.c           정책 판정 — 깨진 입력      (L0)
├── test_detectors.c             감지기 순수 로직           (L0)
└── test_fuse_integration.c      실제 xattr + 콜백          (L1)
```

---

## 각 파일

### `test_fuse_policy.c` — 판정의 본체

정책 문자열 한 줄과 가짜 문맥을 주고 결과를 본다. 최신·레거시 포맷, 시간 범위(분 단위·
자정 넘김), 요일, WiFi·BT·프로세스·네트워크·장치 6축, `deny`/`hide`/`read_only`/`show`/
`auto_run`, `mode:mismatch`.

`show` 와 `auto_run` 이 **차단 상태가 아니라는 현재 동작도 함께 고정한다** — 자식의 그 한 줄이
부모의 `deny`·`read_only` 상속을 취소한다는 뜻이고, 이는 설계상 의도다.

**문맥 픽스처에는 갱신시각이 반드시 들어가야 한다.** 판정기가 조건을 비교하기 전에 신선도부터
보기 때문이다. 시각이 `0` 이면 "감지기가 한 번도 안 떴다" 로 쳐서 조건과 무관하게 차단되므로,
`sample_context()` 는 `mark_context_fresh()` 로 7개 필드를 지금 시각으로 채운 문맥을 돌려준다.
문맥을 직접 만드는 케이스도 같은 함수를 거쳐야 한다.

신선도 관문 자체는 `test_stale_context_denies_only_when_the_axis_is_used()` 가 본다 —
쓰는 축이 낡으면 조건이 맞아도 차단하고 사유가 `CONTEXT_TIMEOUT` 이며, 안 쓰는 축이 낡은 것과
조건이 없는 정책은 영향받지 않는다.

### `test_policy_edge.c` — 깨진 입력과 경계값

같은 파서에 일부러 잘못된 것을 넣는다.

| 보는 것 | 매트릭스 |
|---|---|
| 빈 필드로 자리가 밀림 (`a\|\|b`) | `D9` / F-10 |
| 버퍼를 넘는 정책 | `D10` / F-2 (데몬 쪽은 해결됨. 여기서 보는 건 `policy_eval_line()` 의 4096B 버퍼) |
| 지원하지 않는 필드 수가 조용히 격하됨 | `D11` |
| 시간 조회 실패 | `E6` / F-9 (데몬 쪽 해결됨) |
| 끝이 열린 시간 범위 (`9\|X`) | `D12` / F-12 |
| 낡음 마스크 — 축 독립성·임계 경계·`0`·미래·`NULL` | `E26` (2026-09-22 추가) |

**`E26` 만 성격이 다르다** — 알려진 결함이 아니라 **구현된 동작의 회귀 감시**라 `expect_mask()`
로 정상값을 단정한다. 어긋나면 KNOWN-FAIL 이 아니라 FAIL 이다.

**나머지는 `assert` 를 쓰지 않는다.** 대부분 이미 알려진 결함이라, 올바른 동작을 단정하면
`make test` 가 매번 죽고 결국 아무도 안 돌리게 된다. 대신 e2e 의 `qa_known_fail` 과 같은
방식으로 센다 — 결함이면 `KNOWN-FAIL`, 고쳐졌으면 `★ FIXED`, 예상 밖이면 `FAIL`.
**`FAIL 0` 이면 통과다.**

### `test_fuse_integration.c` — 실제 파일에 붙여서

임시 디렉터리에 진짜 `user.cafs.policy` xattr 을 쓰고 데몬 함수를 직접 호출한다.
폴더 정책 상속, 가장 가까운 비허용 정책 우선, 같은 노드 안의 강도 비교, `deny+hide` 의
목록 처리, 읽기 전용 부모 아래에서 `caf_chmod`·`caf_write` 같은 변경 콜백이 막히는지,
`caf_read` 의 정책 검사, `read` 판정 캐시의 TTL(세대를 안 올려도 1초 뒤 새 정책으로 막힘 —
`E28`·`E29`, 초 경계까지 최대 1.5초 기다린다), 숨김 계열의 `getattr`/`opendir` 차단,
문맥 스냅샷의 원자성을 검사한다. `readdir`는 부모 xattr 변경·rename 뒤 상속 재판정,
자식 `show`/`auto_run`/`deny+hide` 우선순위, `ctx_generation` 변경 뒤 문맥 재판정과
열거 도중 세대 변경 후 다음 항목 재판정까지 고정한다.

여기 쓰는 정책은 **전부 조건이 `X`(무조건부)** 다. 그래서 신선도 관문을 타지 않는다 —
조건 있는 케이스를 추가하게 되면 문맥의 갱신시각을 채워야 한다. 이 파일의 가짜 문맥은
`0x5A` 로 통째로 채워져 있어 갱신시각이 **먼 미래**가 되고, 미래도 낡음으로 친다.

### `test_detectors.c` — 하드웨어 없이 되는 것만

`/proc` PID 필터, BT·WiFi 신호 세기 정렬, BlueZ D-Bus 경로에서 MAC 뽑기, 장치 중복 판정,
기본 라우트 파싱. D-Bus·`wpa_cli`·`libudev` 를 실제로 부르는 부분은 대상이 아니다 —
그건 `QA/수동_체크리스트.md` 로 간다.

---

## 빌드가 이렇게 생긴 이유

```
test_fuse_policy       ← test_fuse_policy.c      + src/policy_eval.c
test_detectors         ← test_detectors.c                             (자족적)
test_fuse_integration  ← test_fuse_integration.c + src/policy_eval.c  + fuse3·pthread·rt
test_policy_edge       ← test_policy_edge.c      + src/policy_eval.c  + fuse3·pthread·rt
                          └─ 테스트 파일이 src/fuse_passthrough.c 를 #include 한다
```

뒤의 둘은 **데몬 구현을 통째로 끌어온다.** `static` 함수(`resolve_policy`,
`evaluate_policy_node`, `caf_*` 콜백)를 직접 부르기 위해서다. 그래서 두 가지가 따라온다.

- **`-D_GNU_SOURCE` 가 필요하다.** 테스트 파일이 시스템 헤더를 먼저 include 하므로
  `fuse_passthrough.c` 상단의 `#define _GNU_SOURCE` 는 이미 늦다(헤더 가드에 걸린다).
  빼면 `copy_file_range(2)` 가 암시적 선언이 되고 `-Werror` 에 걸려 빌드가 멈춘다.
- **`-Wno-unused-parameter` 를 붙인다.** 데몬 콜백은 FUSE 시그니처를 맞추느라 안 쓰는
  인자를 갖는데, `-Wall -Wextra -Werror` 에서는 그것만으로 빌드가 죽는다.

`CFLAGS` 는 `-Wall -Wextra -Werror -std=gnu11 -g` 다. **경고 하나에도 빌드가 멈춘다.**

---

## 주의

- **헤더를 고쳐도 재컴파일되지 않을 수 있다.** `tests/c/Makefile` 의 규칙에 헤더 의존성이
  없다. `include/` 를 건드렸으면 `make -C tests/c clean` 후 다시 돌린다.
- 실제 WiFi·BT·USB·FUSE 마운트 확인은 여기가 아니라 `QA/` 와 `./test.sh run` 이다.
