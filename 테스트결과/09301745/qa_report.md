# CAAFS QA 결과

(2026-09-30 우분투 `QA/.last_report.md` 사본 — 원인 분석은 세마포어 주제로 별도 세션에서)

| 항목 | 값 |
|---|---|
| 실행 시각 | 2026-09-30 17:45:55 |
| 모드 | `all` |
| 호스트 | Linux 6.8.0-138-generic x86_64 |

## 요약

| 단계 | 결과 |
|---|---|
| 빌드 | PASS |
| 단위 테스트 | PASS — C 4개 파일 통과, Python 107개 테스트 통과 |
| E2E 시나리오 | FAIL |

### E2E 시나리오별

| 시나리오 | PASS | FAIL | KNOWN-FAIL | FIXED |
|---|---|---|---|---|
| `01_time_deny` | 7 | 0 | 0 | 0 |
| `02_wifi_deny_hide` | 11 | 0 | 0 | 0 |
| `03_device_read_only` | 9 | 0 | 0 | 0 |
| `04_folder_inherit` | 9 | 0 | 0 | 0 |
| `05_folder_hide_rule` | 9 | 0 | 0 | 0 |
| `06_context_switch` | 15 | 0 | 0 | 0 |
| `07_move_copy_policy` | 9 | 0 | 0 | 0 |
| `08_stale_read` | 8 | 0 | 0 | 0 |
| `09_sema_timeout` | 16 | 1 | 0 | 0 |
| **합계** | **93** | **1** | **0** | **0** |

## 실패 상세

### 09_sema_timeout

```
[FAIL] 09_sema_timeout  케이스: 5. 수집기를 다시 띄우면 세마포어가 새로 만들어진다
   검증      : 수집기 재시작 후 세마포어 값 1
   기대      : value=1
   실제      : value=0
   재현      : bash QA/e2e/09_sema_timeout.sh --only 5
   관련 소스 : src/context_aggregator.c shm_init — sem_unlink (수집기 로그 QA/.artifacts/09_sema_timeout/aggregator.log)
   fuse 로그 : QA/.artifacts/09_sema_timeout/fuse_log.txt
```

## 다음에 할 것

- 위 "실패 상세"의 재현 명령으로 확인하고 고칩니다.
- 테스트 대상 전체 목록: `QA/테스트_매트릭스.md`
