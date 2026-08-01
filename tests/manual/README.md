# 수동·반자동 테스트

이 디렉터리는 실제 Ubuntu/VM 화면, FUSE 마운트, 데스크톱 프로그램 및
하드웨어가 필요한 검사를 담습니다.

- `webui_manual_checklist.md`: 정책 편집 UI, 파일/폴더 정책 CRUD, FUSE의
  deny/read-only, auto_run까지 전체 흐름을 순서대로 확인합니다.
- `check_auto_run_scope.sh`: 여러 확장자의 파일에 auto_run 정책을 설정해
  `xdg-open`이 정확한 대상 파일만 여는지 확인합니다. 실행 전
  `context_aggregator`와 `external_app.py`가 떠 있어야 합니다.

권장 순서:

```bash
make test
./test.sh check
./test.sh webui
# 체크리스트의 UI/FUSE 항목 확인
./test.sh stop
./test.sh run
# 실제 detector와 auto_run 항목 확인
```

`./test.sh run`은 네트워크 인터페이스와 실제 장치를 사용하므로 개발용
VM에서 실행하는 것을 권장합니다. 종료 후 FUSE 마운트와 실행 프로세스가
남아 있으면 `./test.sh stop`으로 정리합니다.
