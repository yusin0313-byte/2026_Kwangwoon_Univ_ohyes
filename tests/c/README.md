# C 자동 테스트

이 디렉터리의 테스트는 더 이상 명세 전용 파일이 아닙니다. 실제 FUSE와
detector가 사용하는 순수 로직을 직접 컴파일하고 실행합니다.

- `test_fuse_policy.c`: 현재 정책 문자열 형식(최신/레거시), 시간 범위,
  Wi-Fi·Bluetooth·프로세스·네트워크·장치 컨텍스트, deny/hide/read-only
  결과를 검증합니다. `show`와 `auto_run`은 FUSE 차단 상태가 아니라는 현재
  동작도 고정합니다.
- `test_fuse_integration.c`: 임시 디렉터리의 실제 `user.cafs.policy` xattr를
  사용해 폴더 정책 상속, 가장 가까운 비허용 정책 우선, 같은 노드의 정책
  강도 비교, deny+hide 목록 처리, read-only 부모 아래의 FUSE 변경 콜백
  차단을 검증합니다. `readdir`는 부모 xattr 변경·rename 뒤 상속 재판정,
  자식 `show`/`auto_run`/`deny+hide` 우선순위, `ctx_generation` 뒤 문맥
  재판정과 **열거 도중 세대 변경 뒤 다음 항목 재판정**까지 고정합니다. 실제 FUSE
  마운트는 필요하지 않습니다.
- `test_policy_edge.c`: 정책 파서·판정의 **경계값과 실패 모드**.
  빈 필드로 인한 파싱 밀림(D9/F-10), 미지원 필드 수의 조용한 격하(D11),
  4096B 초과(D10/F-2 — **2026-08-25 확인, 데몬 쪽은 해결됐고 여기서 보는 건
  `policy_eval_line()` 의 4096B 버퍼다**), 시간 조회 실패(E6/F-9 — 데몬 쪽 해결됨),
  끝이 열린 시간 범위(F-12).
  **여기 있는 것 대부분은 이미 알려진 결함이라 `assert` 를 쓰지 않는다.**
  올바른 동작을 assert 하면 `make test` 가 매번 죽어 아무도 안 돌리게 된다.
  대신 e2e 의 `qa_known_fail` 과 같은 방식으로 집계한다 —
  결함이면 KNOWN-FAIL, 고쳐졌으면 `* FIXED`, 예상 밖이면 FAIL.
  **FAIL 0 이면 통과다.**
- `test_detectors.c`: `/proc` PID 필터, BT/Wi-Fi 신호 정렬, BlueZ 경로의
  MAC 변환, 장치 중복 판정, 기본 라우트 파싱을 검증합니다. 하드웨어와
  D-Bus, `wpa_cli`, `libudev`가 필요 없는 부분만 자동화합니다.

Ubuntu 개발 환경에서 다음 명령으로 실행합니다.

```bash
make -C tests/c test
```

전체 Python 테스트와 함께 실행하려면 저장소 루트에서 `make test` 또는
`./test.sh check`를 사용합니다. `make test`는 먼저 `caafs_daemon`까지
컴파일하므로 FUSE 소스 자체의 빌드 오류도 확인합니다. 실제
Wi-Fi/Bluetooth/USB/FUSE 마운트는
`QA/수동_체크리스트.md` 와 `./test.sh run` 으로 별도 확인합니다.
