# PLAN — aggregator TUI 겹침·잔상 제거 (2026-10-11)

## 목표
`context_aggregator` 상태 화면에서 구역끼리 같은 행을 덮는 것과, 목록이 줄어도 옛 행이 남는 것을 없앤다.
공유 메모리에 쓰는 값·순서·세마포어 계약은 건드리지 않는다(표시만).

## 원인
- 구역별 행 번호를 상수(`MAX_BT_DEVICE` 20 등)로 박아 계산한다 → BT 구분선/CONNECTED BT 제목(22행),
  CONNECTED BT/WiFi 목록(23~30행), CONNECTED WIFI/PROCESS 제목(44행) 등 8곳이 겹친다
- `clrtoeol`/`erase`/`clear` 호출이 하나도 없다 → 줄어든 목록·짧아진 문자열의 잔상
- `mvprintw` 가 폭을 넘으면 다음 행으로 넘친다(긴 SSID·장치명)

## 접근
각 `shm_update_*()` 의 `mvprintw` 를 지우고, 갱신 뒤 `draw_screen()` 하나를 부른다.
`draw_screen()` 은 `erase()` 후 공유 메모리 값으로 위에서부터 **누적 행**으로 전부 다시 그린다.
- `erase` 는 curses 버퍼만 비우고 `refresh` 가 바뀐 글자만 보내므로 깜박이지 않는다
- 한 줄 출력 `tui_line()` 은 폭 `COLS-1` 로 자르고, 높이를 넘는 행은 그리지 않고 센 뒤 맨 아래에 안내
- 그리기를 `sem_post` 뒤로 옮긴다 — 수집기가 유일한 writer·단일 스레드라 자기 값을 읽는 데 세마포어가 필요 없고, 세마포어 보유 시간이 줄어든다
- 순서: 시각 → BT → CONNECTED BT → WIFI → CONNECTED WIFI → GATEWAY → DEVICE → PROCESS. 빈 목록은 `(none)`
- 문구는 영어 유지(`-lncurses` 라 한글 폭 처리가 안 된다)

## 수정 파일
| 파일 | 내용 |
|---|---|
| `src/context_aggregator.c` | `#include <stdarg.h>`, `tui_line()`·`draw_screen()` 추가, `shm_update_*` 7개의 `mvprintw`·`refresh` → `draw_screen()`, `main()` 에서 `curs_set(0)` 뒤 `draw_screen()` 1회 |
| `CLAUDE.md` | 아키텍처 aggregator 항목에 TUI 그리기 방식 한 줄 |
| `QA/수동_체크리스트.md` | §5-1 "지운 행이 화면에 안 남는다" 에 확인 날짜 한 줄(VM 확인 후) |

## 주의
- 판정·공유 메모리 레이아웃 무변경 → `make test`·`make qa` 결과가 같아야 한다
- 터미널 높이가 모자라면 아래 구역(DEVICE·PROCESS)이 잘린다 — 잘린 행 수를 맨 아래 줄에 표시
- 확인: VM 에서 `make` → `./test.sh run` → BT 기기 끄기/USB 빼기로 목록이 줄 때 잔상 없는지, 창 크기 줄였을 때 안내 줄
