# WiFi 슬롯 16 + 1단계(하한·BSS 만료·15초) 검증 — 2026-09-30 17:44~17:53

Ubuntu VM(카페). `make clean && make && make -C detector clean && make -C detector` 후 실행.
대상 변경: `plans/PLAN_wifi_감지개수_16_2026-09-30.md`, `plans/PLAN_wifi_장소판정_2026-09-30.md` 1단계
(`include/caafs_struct.h` `WIFI_CONTEXT_NEEDED 16`·`WIFI_SIGNAL_FLOOR -80`, `src/backend/api_server.py`,
`detector/wifi_detector.c`).

## 집계

| 항목 | 결과 |
|---|---|
| 빌드 | PASS — 경고 1개(`context_aggregator.c:1` `_DEFAULT_SOURCE` 재정의, 기존 것) |
| `make test-c` | PASS — `test_fuse_policy`·`test_fuse_integration`·`test_detectors` 통과, `test_policy_edge` PASS 17 / KNOWN-FAIL 6 / FIXED 0 / SKIP 2 / FAIL 0 |
| `make test-python` | PASS — 107개 |
| `make qa` 빌드·단위 | PASS |
| `make qa` e2e | **PASS 93 / FAIL 1 / KNOWN-FAIL 0** — `09_sema_timeout` FAIL 1 |
| 인터페이스 | 인터넷 `ens33`(가상 유선, `via 192.168.141.2`), WiFi 는 USB 동글 `wlx90de803214ba` 하나 → 스캔이 인터넷과 겹치지 않음 |
| 감지기 화면 | `bss_exp=1 OK` |
| `GET /api/context` WiFi 개수 | 처음 0개(동글이 AP 를 못 잡던 때), 재확인 시 감지기 화면(-80 이상)과 일치 |
| 핫스팟 켜기·끄기 | 나타나고 사라짐 — 빠름(시간 미측정) |

## e2e 시나리오별

```
  - 01_time_deny               PASS 7
  - 02_wifi_deny_hide          PASS 11
  - 03_device_read_only        PASS 9
  - 04_folder_inherit          PASS 9
  - 05_folder_hide_rule        PASS 9
  - 06_context_switch          PASS 15
  - 07_move_copy_policy        PASS 9
  - 08_stale_read              PASS 8
  - 09_sema_timeout            FAIL 1
```

**`09_sema_timeout` 실패 상세는 같은 폴더 `qa_report.md`** — 케이스 5 "수집기를 다시 띄우면 세마포어가 새로 만들어진다"
에서 재시작 후 세마포어 값이 1 이 아니라 0. 재현 `bash QA/e2e/09_sema_timeout.sh --only 5`.
우분투에서 처음 돌린 세마포어 검사(매트릭스 `E30`)이고 WiFi 변경과 무관하다고 본다(구조체 크기에 영향받는
`02`·`06`·`08` 이 통과). 원인 분석은 별도 세션.

## `test_policy_edge` KNOWN-FAIL 6 (기존과 같음)

`D9-1`, `D9-3`, `D11-1`, `D11-2`, `F12-1`, `D10-2`. SKIP: `E6-3`, `D10-1`.

## 카페 스캔 (`wifi_survey.sh scan cafe 10`, BSSID 생략)

| 회차 | 잡힌 AP | 비고 |
|---|---|---|
| 1~6 | 1개 | 휴대폰 핫스팟(로컬 관리 MAC) -60~-64 |
| 7~8 | 2개 | + 공유기 -76 |
| 9~10 | 4개 | + 공유기 -72~-76, -80 — USB 허브를 위로 돌린 뒤 |

- 주파수 전부 2.4 GHz(2427~2462) — 동글이 2.4 GHz 만 본다
- 측정 당시 `bss_expiration_scan_count` 가 1 (감지기가 걸어 둔 값)
- 원자료는 Ubuntu `QA/.wifi_survey/cafe.csv` (BSSID 포함, 커밋 금지)
