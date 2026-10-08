# WiFi `min<K>` K-of-N(2단계) 검증 — 2026-09-30 18:50

Ubuntu VM. 대상 변경: `plans/PLAN_wifi_장소판정_2026-09-30.md` 2단계
(`src/policy_eval.c`, `src/backend/api_server.py`, `src/external_app.py`, `src/frontend/src/App.jsx`·`wifiCondition.js`).

## 집계

| 항목 | 결과 |
|---|---|
| `make test-c` | PASS — `-Wall -Wextra -Werror` 컴파일 통과, `test_fuse_policy`(새 `test_wifi_*` 5개 포함) 통과, `test_policy_edge` PASS 17 / KNOWN-FAIL 6 / FAIL 0(이전과 같음) |
| `make test-python` | PASS — **120개**(이전 107 + `WifiKOfNTests` 13: api_server 7, external_app 6) |
| `make qa` e2e | PASS 96 / FAIL 1 — `02_wifi_deny_hide` **PASS 14**(이전 11 + 새 케이스 6~8), `09_sema_timeout` FAIL 1(이전과 같은 케이스 5, WiFi 무관 — `테스트결과/09301745/qa_report.md`) |
| 웹 UI 수동 | Wi-Fi 선택 시 "선택한 AP n대 중 [K]대 이상" 표시, 로컬 관리 MAC 후보는 "이동형·가상 AP 일 수 있어 판정에서 제외됩니다" 로 선택 불가 — 확인 |
| `npm test` | PASS — 19개(`wifiCondition.test.js` 7 포함, 18:55) |

## e2e 시나리오별

```
  - 01_time_deny               PASS 7
  - 02_wifi_deny_hide          PASS 14
  - 03_device_read_only        PASS 9
  - 04_folder_inherit          PASS 9
  - 05_folder_hide_rule        PASS 9
  - 06_context_switch          PASS 15
  - 07_move_copy_policy        PASS 9
  - 08_stale_read              PASS 8
  - 09_sema_timeout            FAIL 1
```
