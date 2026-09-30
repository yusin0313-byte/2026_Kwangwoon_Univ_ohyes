# 공유 메모리 크기 불일치 시 시작 거부(A-3) 실측 — 2026-09-23 15:09

`make clean && make` → `bash check_shm_size.sh` · Ubuntu VM.
수집기 없이 가짜 세그먼트 + 값 1 세마포어를 만들어 두고 `caafs_daemon` 을 띄운다.
대상 코드는 `src/fuse_passthrough.c` 의 `shm_check_size_before_mount()` — `main()` 이 마운트 전에
세그먼트 크기를 `sizeof(Context)`(121520B)와 비교해 다르면 마운트하지 않고 종료 코드 1 로 끝난다.
**현재 코드 기준 실측은 이것이다.** 이전 판은 `테스트결과/09231450/`(`<` 비교, 수정 전 `Bus error`),
`테스트결과/09231458/`(마운트한 채 문맥만 안 읽음).

## 집계

| 세그먼트 | 기대 | 종료 | 터미널 메시지 | `fuse_log.txt` |
|---|---|---|---|---|
| 100B | 시작 거부 | PASS — 마운트 없이 exit 1 | PASS | PASS |
| 1048576B | 시작 거부 | PASS — 마운트 없이 exit 1 | PASS | PASS |
| 없음 | 기존대로 마운트 | PASS — 정상 마운트 | — | — |

**PASS 7 / FAIL 0.** 사전 점검에서 소스·바이너리 모두 "수정 반영됨".

## 출력

```
== 사전 점검
  소스: 수정 반영됨
  바이너리: 수정 반영됨

== 케이스: 세그먼트 100B (크기 불일치 → 시작 거부 기대)
  [PASS] 마운트 없이 종료 (exit=1)
  [PASS] stderr: [caafs_daemon] 공유 메모리 크기 불일치: 100 != 121520 (sizeof(Context))
  [PASS] 로그: [2026-09-23 15:09:25] pid = 8120 [ERROR] shm size mismatch: 100 != 121520 — refusing to start

== 케이스: 세그먼트 1048576B (크기 불일치 → 시작 거부 기대)
  [PASS] 마운트 없이 종료 (exit=1)
  [PASS] stderr: [caafs_daemon] 공유 메모리 크기 불일치: 1048576 != 121520 (sizeof(Context))
  [PASS] 로그: [2026-09-23 15:09:25] pid = 8137 [ERROR] shm size mismatch: 1048576 != 121520 — refusing to start

== 케이스: 세그먼트 없음 (수집기 미실행 → 기존대로 마운트 기대)
  [PASS] 정상 마운트

PASS 7 / FAIL 0
```

## 범위 밖

- 마운트 뒤 세그먼트가 바뀌는 경우 — `shm_attach()` 가 한 번 더 보지만(종료 대신 미매핑) 이 실측에서 재현하지 않았다.
  매핑한 뒤에 줄어드는 경우는 여전히 `SIGBUS` 다.
- 크기는 같고 필드 순서·타입만 다른 경우 — 크기로는 못 잡는다.
- `check_shm_size.sh` 는 일회성이라 지운다. 절차는 `plans/PLAN_shm크기검증_2026-09-23.md`.
