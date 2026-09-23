# 공유 메모리 크기 검증(A-3, `!=` 판) 실측 — 2026-09-23 14:58

`make clean && make` → `bash check_shm_size.sh` · Ubuntu VM.
수집기 없이 가짜 세그먼트 + 값 1 세마포어를 만들어 두고 마운트한다. 크기는 `sizeof(Context)`(121520B)보다
작은 100B, 큰 1MB 두 가지다. 정책은 `process` 축에 없는 경로를 건 `deny` — 문맥을 읽으면 허용,
못 읽으면 `CONTEXT_TIMEOUT` 차단이다. 대상 코드는 `src/fuse_passthrough.c` 의 `shm_attach()` 이며
`fstat` 크기가 `sizeof(Context)` 와 **다르면** 붙지 않는다.
`<` 판 실측(수정 전 `Bus error` 포함)은 `테스트결과/09231450/`.
**이 실측은 "마운트한 채 문맥만 안 읽는" 판이다**(2026-09-23 확인 — 이후 크기가 다르면
시작을 거부하도록 바뀌었다. 지금 코드 기준 실측은 `테스트결과/09231509/` 를 본다).

## 집계

| 세그먼트 | 데몬 생존 | 정책 파일 차단 | `shm size mismatch` 로그 |
|---|---|---|---|
| 100B | PASS | PASS | PASS |
| 1048576B | PASS | PASS | PASS |

**PASS 6 / FAIL 0.** 사전 점검에서 소스·바이너리 모두 "수정 반영됨".

1MB 케이스는 옛 코드로 돌려도 차단이 나온다(내용이 전부 0 이라 갱신시각 0 → stale).
수정 여부는 로그 줄로 가른다.

## 출력

```
== 사전 점검
  소스: 수정 반영됨
  바이너리: 수정 반영됨

== 케이스: 세그먼트 100B
  [PASS] 데몬 생존
  [PASS] 정책 파일 차단 (Permission denied — fail-close)
  [PASS] 로그: [2026-09-23 14:58:12] pid = 4110 [ERROR] shm size mismatch: 100 != 121520 (aggregator build mismatch or died before ftruncate)

== 케이스: 세그먼트 1048576B
  [PASS] 데몬 생존
  [PASS] 정책 파일 차단 (Permission denied — fail-close)
  [PASS] 로그: [2026-09-23 14:58:14] pid = 4134 [ERROR] shm size mismatch: 1048576 != 121520 (aggregator build mismatch or died before ftruncate)

PASS 6 / FAIL 0
```

## 범위 밖

- 붙은 뒤 세그먼트가 바뀌는 경우(옛 빌드 수집기 재시작 등) — 검사는 붙는 시점 1회다.
- 크기는 같고 필드 순서·타입만 다른 경우 — 크기로는 못 잡는다.
- `check_shm_size.sh` 는 일회성이라 지운다. 절차는 `plans/PLAN_shm크기검증_2026-09-23.md`.
