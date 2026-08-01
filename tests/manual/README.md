# 수동/반자동 테스트

`tests/*.py`(자동, 실제 통과), `tests/c/*.c`(명세서용, 아직 컴파일 안 됨)와 달리
이 폴더는 **실제 데스크톱 화면을 봐야 확인되는 것들**을 모아둡니다.

- **`webui_manual_checklist.md`** — 담당 영역(정책 설정기 웹 UI, external_app.py,
  파일 단위 deny/read_only) 전체를 순서대로 훑는 체크리스트. 여기부터 시작하면 됨.

- **`check_auto_run_scope.sh`** — auto_run 적용 범위 확인. `xdg-open`은 파일
  경로만 받고 어떤 프로그램을 열지는 OS의 MIME 기본 프로그램 설정에 맡기기
  때문에, "어떤 프로그램까지 되는가"는 실제로는 "어떤 파일 타입까지 되는가"를
  하나씩 눈으로 확인하는 문제입니다. 이 스크립트는 파일마다 정책을 걸고
  기다렸다가 창 개수 변화로 대략적인 신호만 잡아주고, 최종 판정은 사람이
  화면 보고 y/n으로 입력합니다.
  - 실행 전에 `context_aggregator` + `external_app.py`가 떠 있어야 함
    (`./test.sh run` 또는 `./test.sh webui`).
  - 확인 권장 파일 타입: `.pdf` `.pptx` `.docx` `.txt` `.png` `.jpg` `.mp4`
    `.zip`, 확장자 없는 파일(기본 프로그램 못 찾을 때 동작 확인용), 폴더 하나.
