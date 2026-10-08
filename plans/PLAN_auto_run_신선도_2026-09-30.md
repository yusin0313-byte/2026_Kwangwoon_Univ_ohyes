# PLAN — auto_run / auto_close 문맥 신선도 판정 (2026-09-30)

## 1. 큰 틀

### 목표
`external_app.py` 의 `auto_run`/`auto_close` 판정에 **데몬과 같은 신선도 규칙**을 넣는다.
정책이 참조하는 축이 낡았거나 문맥 API 가 **2회 연속** 실패하면 그 정책을 **비활성**으로 본다
→ 새로 열지 않고, 이미 열린 창은 `auto_close` 로 닫는다(fail-close). 매트릭스 `H19` 를 닫는다.

### 왜 필요한가
- `external_app` 은 백킹 디렉터리 `/tmp/fuse_root` 를 스캔하고 **그 경로를 직접 `xdg-open`** 한다
  (`external_app.py:16`, `test.sh:6,315`). 이 흐름에는 `caafs_daemon` 이 끼지 않는다 —
  `CONTEXT_TIMEOUT`·`deny`·`read_only` 어느 것도 적용되지 않는다.
- 그래서 `external_app` 이 이 흐름의 **유일한 판정자**다. 지금은 `updated_at` 을 받고도 안 읽어서
  감지기를 죽이면 마지막 문맥으로 계속 판정한다 → 열린 창이 안 닫히고, 새로 열 수도 있다.
  문맥 타임아웃이 막으려던 "감지기를 죽여 문맥을 얼리는 우회"가 여기서는 그대로 통한다.
- API 실패 시에는 주기를 건너뛰므로(`:745-747`) `api_server` 를 죽여도 같은 우회가 된다.

### 범위
- 포함: `src/external_app.py`, `tests/test_external_app.py`, 관련 문서
- 제외: `api_server.py` 미리보기 신선도(`F10`) — 별도 작업. `api_server.py` 는 건드리지 않는다
  (응답에 `updated_at` 이 이미 있다, `api_server.py:288-296`).
- 제외: 임계값 단일화(C·Python 공용 설정). 이번에는 Python 사본 + 짝 주석으로 둔다.

### 접근
판정 위치는 `external_app.py` 의 감시 루프. `policy_matches_context()` 는 **건드리지 않는다** —
기존 테스트가 `updated_at` 없는 문맥으로 부르므로, 안에 넣으면 전부 낡음 판정이 돼 깨진다.
별도 함수로 신선도를 보고 루프에서 AND 한다.

## 2. 디테일

### 2-1. 임계 상수 (`external_app.py` 상단)
`policy_eval.c:381-385` 와 **같은 값**. 한쪽을 바꾸면 다른 쪽도 바꾸라는 주석을 양쪽에 단다
(C 쪽 주석 추가는 C 코드 수정이므로 따로 확인받는다 — 생략 가능).

| 키(`updated_at` 응답 키) | 초 |
|---|---|
| `bt` | 30 |
| `connected_bt` | 30 |
| `wifi` | 90 |
| `connected_wifi` | 90 |
| `process` | 5 |
| `gateway` | 90 |
| `device` | 30 |

`CONTEXT_FAIL_LIMIT = 2` — API 연속 실패 허용 횟수.

### 2-2. `policy_stale_axes(policy, updated_at, now)` 신설
반환: 낡은 축 이름 리스트(비면 신선).

- 조건이 빈 목록(`X`)인 축은 보지 않는다 (`policy_eval.c` 와 동일 — 안 그러면 시간 조건만 쓰는 정책도 잠긴다)
- `wifi` → `wifi` 만 본다 (데몬 `:454` 와 동일. `connected_wifi` BSSID 를 값 비교에 섞는 것과 별개)
- `bt` → `bt`, `process` → `process`, `device` → `device`
- `network` → 토큰 접두어별
  - `gw:` / `subnet:` / `vpn:` → `gateway`
  - `connected_wifi:` → `connected_wifi`
  - `connected_bt:` → `connected_bt`
- 낡음 조건 (`timestamp_expired()` 와 동일): 값이 없음·`0` 이하 / `now` 보다 미래 / `now - 값 > 임계`
- `now` 는 `time.time()` (데몬 `time(NULL)` 과 같은 epoch 초)

### 2-3. `context_monitor_thread` 수정 (`:738`)

```
fail_count = 0
loop:
    refresh_registry()
    context = fetch_current_context()
    if context is None or "error" in context:
        fail_count += 1
        if fail_count < CONTEXT_FAIL_LIMIT:   # 1회 실패 → 지금처럼 건너뜀
            sleep(10); continue
        context = None                        # 2회째부터 → 전 정책 비활성으로 진행
    else:
        fail_count = 0

    for 정책:
        if context is None:            active = False, reason = "context unavailable"
        elif stale = policy_stale_axes(...): active = False, reason = "context stale (축들)"
        else:                          active = policy_matches_context(...)
        (이하 열기/닫기 분기는 기존과 같다)
```

- `mode:mismatch` 도 낡음·실패면 비활성 — "낡음"을 "벗어남"으로 치면 `mismatch` 정책이 파일을 열어 버린다
- 닫을 때 사유를 로그로 남긴다: `[auto_close] context stale (process): <파일>` /
  `[auto_close] context unavailable: <파일>`. 문맥 이탈 닫기(기존 `[auto_run reset]`)와 구분된다
- 실패가 계속되는 동안 **이미 닫은 것을 반복해서 닫지 않는다** — `triggered` 에서 빠지므로 기존 분기 그대로면 된다
- 실패 판정까지 걸리는 시간: 폴링 10초 × 2회 ≈ 최대 20초 + API 타임아웃(3초 × 2)

### 2-3a. 검토 후 보정 (2026-09-30, 구현 전)
검토에서 2-3 의 두 곳을 고친다. 판정을 참/거짓 둘이 아니라 **활성 / 비활성 / 판단 불가** 셋으로 둔다.

1. **판단 불가(낡음·API 실패)는 "이탈"이 아니다.** 2-3 대로 비활성으로 처리하면
   `auto_close` 가 없는 정책도 `triggered` 에서 빠진다. 그러면 감지기가 잠깐 재시작되어
   다시 신선해지는 순간 **같은 파일이 또 열린다.** 그래서 판단 불가일 때는:
   - 아직 안 열었으면 열지 않는다
   - 열었고 `auto_close` 면 닫고 `triggered` 에서 뺀다(창이 닫혔으니 다음 진입 때 다시 여는 게 맞다)
   - 열었고 `auto_close` 가 아니면 **`triggered` 를 유지**한다(닫을 창도 없고, 재진입도 아니다)
2. **API 실패 시 시간 조건만 있는 정책은 판정한다.** 데몬도 스냅샷 실패 때 문맥 축을 쓰는
   줄만 막고 시간만 쓰는 줄은 평소대로 본다(`policy_eval.c:447-451`). 2회째 실패부터
   문맥 축을 쓰는 정책만 판단 불가로, 나머지는 빈 문맥으로 평소처럼 판정한다.
   1회째 실패는 지금처럼 주기 전체를 건너뛴다.
3. `network` 토큰 중 `gw:`/`subnet:`/`vpn:`/`connected_wifi:`/`connected_bt:` 가 아닌 것은
   신선도를 보지 않는다 — 데몬(`:474-488`)과 같다.

루프 본문은 `_monitor_tick(registry, context, fail_count, now, now_epoch)` 로 떼어내고
다음 `fail_count` 를 돌려준다(2026-09-30 확정).

### 2-4. 테스트 (`tests/test_external_app.py`)
`policy_stale_axes` 단위:
1. 참조 축이 모두 신선 → `[]`
2. `process` 조건 + `process` 6초 전 → `["process"]`, 4초 전 → `[]`
3. 조건이 `X` 인 축이 낡아도 무시
4. `network` 가 `connected_bt:` 만 → `connected_bt` 만 본다 (`gateway` 가 낡아도 `[]`)
5. 갱신시각 `0` / 미래 / 키 없음 → 낡음

감시 루프(한 주기만 돌게 `time.sleep` 을 예외로 끊는 방식, 또는 루프 본문을 함수로 분리):
6. 열린 상태 + 문맥 낡음 → `close_auto_run_process` 호출, `triggered` 에서 제거
7. API 실패 1회 → 닫지 않음 / 2회 연속 → 닫음 / 실패 뒤 성공하면 카운터 초기화

> 루프 테스트를 위해 루프 본문을 `_monitor_tick(registry, context, now)` 같은 함수로 **분리할 수 있다**.
> 동작은 같고 테스트만 쉬워진다. 변경안 제시 때 분리 여부를 같이 확인받는다.

### 2-5. QA 영향 확인 (`QA/autorun/run.sh`)
- `fake_context.py` 는 한 번 쓰고 끝나지만 **값이 없어도 갱신시각은 찍는다**. device 임계 30초.
- 진입 → 이탈 사이 시간: `WAIT_SEC`(15초) + edit 회차 조작(약 7초) ≈ 22초 < 30초 → **영향 없음 예상**. 여유 8초.
- 이탈(`--clear`) 뒤·진입 전 관찰에서는 낡아도 결과가 같다(어차피 비활성).
- 수정 없이 `make qa-autorun` 으로 확인만 한다. 회귀가 나면 관찰 중 주기적 재주입을 넣는다.

### 2-6. 문서 갱신
| 파일 | 내용 |
|---|---|
| `CLAUDE.md` | 신선도 절 "`external_app.py` 의 `auto_run` 은 신선도를 보지 않는다" → 구현 사실로. `auto_run` 절에 **백킹 경로를 직접 연다(데몬 미경유)**·API 2회 실패 시 닫음 추가. "`read_only` 걸린 파일은 `store()` 를 데몬이 막는다" 서술은 백킹 경로라 성립하지 않을 가능성 → 확인 필요 표시 |
| `QA/테스트_매트릭스.md` | `H19` 상태 갱신, 필요하면 "API 연속 실패 시 닫음" 항목 추가, 변경 이력 한 줄 |
| `산출물/07_데이터_설계서.md:141` | ✘ → ✔ |
| `산출물/10_테스트_결과서.md:90` | `H19` 분리, 상태 갱신 |
| `산출물/14_보안_위협분석서.md:38` | "차단은 유지" 는 `auto_run` 경로에서 사실이 아님(데몬 미경유) → 정정 |
| `산출물/15_위험_이슈_관리대장.md:32` | `IS-06` 에서 `H19` 분리·상태 갱신 (`F10` 은 열림 유지) |
| `산출물/03` 추적표 | 관련 행 있으면 갱신 |

### 2-7. 순서
1. `external_app.py` 변경안 제시 → 승인 → 백업(`Claude/0930_2/src/external_app.py`) → 적용
2. `tests/test_external_app.py` 변경안 제시 → 승인 → 백업 → 적용
3. 사용자 우분투 실행: `make test-python` → `make qa-autorun`
4. 실측 확인(수동): 전체 스택에서 process 조건 `auto_run`+`auto_close` 정책 → 파일 열림 확인 →
   `process_detector` 종료 → 10~15초 안에 닫히는지 / `api_server` 종료 → 20~26초 안에 닫히는지
5. 결과 확인 후 문서 갱신(2-6)

### 2-8. 주의사항
- 임계값이 C·Python 두 벌이다. 짝 주석 필수.
- `api_server` 재시작이 20초를 넘으면 열린 문서가 닫힌다(`.docx`/`.pptx` 는 UNO 저장 후, 그 밖은 `wmctrl -ic`). 의도된 동작이다.
- 감지기 없이 도는 구성(`./test.sh webui`)에서는 `external_app` 이 안 뜨므로 영향 없다.
- WiFi·BT 없는 기기에서 그 축을 조건에 쓰면 `auto_run` 이 **절대 안 뜬다** — 데몬과 같은 fail-close.
