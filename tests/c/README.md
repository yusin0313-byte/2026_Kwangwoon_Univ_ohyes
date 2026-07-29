# C 테스트 (명세서용)

이 폴더의 `.c` 파일들은 **지금 당장 컴파일되지 않습니다.** 대상 로직이 아직 실제
소스에 그대로 노출돼 있지 않아서(별도 파일로 안 분리됐거나 `static`으로 묻혀 있음)
그렇습니다 — 대신 "이게 실제로 통과해야 하는 동작"을 assert 형태로 미리 적어둔
명세서라고 보시면 됩니다. 각 파일 맨 위 주석에 무엇을 먼저 손봐야 컴파일되는지
정확히 적어뒀습니다.

- **`test_policy_priority.c`** — `PolicyPriorityDesign.md`(리포 루트)에서 설계한
  FUSE 폴더 우선순위 판정 로직(`resolve_policy`, `severity_rank`,
  `should_hide_from_listing` 등)의 명세. `evaluate_policy_line` 등을
  `fuse_passthrough.c`에서 `policy_eval.c`/`.h`로 분리해야 실제로 돌아갑니다
  (그 분리 작업 자체는 이 파일에 포함 안 되어 있음 — FUSE 담당자 몫).
- **`test_detectors.c`** — `detector/*.c` 안에서 하드웨어와 무관한 순수 로직만
  골라서(`is_number`, `compare_rssi`, `extract_mac`, `find_dup`) 검증합니다.
  `wifi_detector.c`/`gateway_detector.c`는 지금 구조상 `iw`/`wpa_cli` 호출과
  뒤섞여 있어서 분리된 순수 로직이 없어 이번엔 다루지 않았습니다.

파이썬 테스트(`tests/*.py`)는 지금 그대로 돌아가는 실제 테스트고, 이 폴더만
"나중에 코드가 갖춰지면 통과해야 하는" 명세서 성격이 다릅니다.
