# 공유 메모리 크기 검증(A-3) 실측 — 2026-09-23 14:50

`bash check_shm_size.sh` · Ubuntu VM · 수집기 없이 100B 세그먼트 + 값 1 세마포어를 만들어 둔 뒤 마운트.
정책은 `process` 축에 없는 경로를 건 `deny` — 문맥을 읽으면 허용, 못 읽으면 `CONTEXT_TIMEOUT` 차단이다.
대상 코드는 `src/fuse_passthrough.c` 의 `shm_attach()` `fstat` 크기 검사다.
**이 실측은 `<` 비교 판이다**(2026-09-23 확인 — 이후 `!=` 로 넓히고 로그 문자열이
`shm size mismatch` 로 바뀌었다. `!=` 판 실측은 `테스트결과/09231458/` 을 본다).

## 집계

| | 수정 전 (14:47) | 수정 후 (14:50) |
|---|---|---|
| 데몬 | **`Bus error (core dumped)`** — 마운트 직후 사망 | PASS — 생존 |
| 정책 파일 `cat` | (마운트 끊김) | PASS — `Permission denied` (fail-close) |
| `fuse_log.txt` | — | PASS — `shm too small` 로그 |

**PASS 3 / FAIL 0.** `sizeof(Context)` 는 121520B 다.

## 출력

```
== 사전 점검
== 가짜 공유 메모리 준비 (100B)
== caafs_daemon 마운트
== 결과
  [PASS] 데몬 생존 (SIGBUS 로 안 죽음)
  [PASS] 정책 파일 차단 (Permission denied — fail-close)
  [PASS] 로그: [2026-09-23 14:50:03] pid = 3755 [ERROR] shm too small: 100 < 121520 (aggregator build mismatch or died before ftruncate)

PASS 3 / FAIL 0
```

수정 전(같은 조건):

```
./check_shm_size.sh: line 153:  3556 Bus error               (core dumped) ( ... "$DAEMON" "$MOUNT" -f -s ) > ... 2>&1
[중단] 마운트 실패. daemon.log:
```

## 주의

- 수정 전 실행은 소스가 이미 수정본인데 `make` 가 "Nothing to be done" 이라 **옛 바이너리로 돈 것**이다.
  `make clean && make` 뒤 수정 후 결과가 나왔다. VM 으로 옮긴 소스는 재빌드가 건너뛰어질 수 있다.
- 검사는 붙는 시점 1회다. 붙은 뒤 세그먼트가 줄어드는 경우는 이 실측 범위 밖이고, 여전히 못 막는다.
- `check_shm_size.sh` 는 일회성이라 지운다. 절차는 `plans/PLAN_shm크기검증_2026-09-23.md` 3단계에 있다.
