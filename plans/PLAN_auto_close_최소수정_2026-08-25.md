# 계획 — auto_close 최소 수정 (2026-08-25)

## 목표

**`.pptx`/`.docx` 를 깨끗한 상태(아무것도 안 열려 있음)에서 자동 종료되게 만든다.**
설계를 새로 하지 않는다. **함수 하나를 고치고 하나를 새로 만든다.**

## 진단 한 줄

**열 때 창을 기억해 두는 것이 틀렸다.** LibreOffice 는 로고 창(스플래시)이 먼저 떠서
그게 기억되고, 닫을 때 그 로고 창을 닫으며 `returncode == 0` 이라 **성공으로 판정해
폴백까지 건너뛴다**(`external_app.py:255-262`). 문서 창은 아무도 안 닫는다.

→ **닫을 때 파일명으로 창을 다시 찾으면 된다.** 그러면 스플래시 오인(H11)·창 재사용(H15)·
단일 인스턴스(H7) 세 가지가 한 번에 풀린다. 뿌리가 같기 때문이다.

## 고칠 것 — 두 곳뿐

### ① 신설 `find_windows_for_file(file_path)` (~15줄)

`list_open_windows()` 를 돌며 **제목에 파일명 또는 확장자 뗀 이름이 든 창**을 전부 돌려준다.
매칭 규칙은 `find_opened_window():200-215` 에 이미 있는 것을 그대로 쓴다 — 새로 만들지 않는다.

### ② 교체 `close_auto_run_process()` (`:243-277`)

```
지금                              바꾼 뒤
────────────────────────────      ──────────────────────────────────
기억해 둔 window_id 를 닫는다      파일명으로 창을 다시 찾아 전부 닫는다
returncode 로 성공 판정            0.3초 간격 3회 재조회로 사라졌는지 확인
실패 시 pkill -f <경로>            실패면 로그만 남긴다 (pkill 제거)
```

- **`pkill -f` 는 지운다.** 그 경로 문자열이 든 남의 프로세스까지 죽인다.
  게다가 LibreOffice 는 문서 여러 개를 `soffice.bin` 하나가 들고 있어
  **프로세스를 죽이면 사용자가 따로 열어둔 문서까지 같이 죽는다.**
- `launcher_process.terminate()` 는 그대로 둔다 — `xdg-open` 런처라 부수 효과가 없다.

### (선택) ③ `open_auto_run_session()` 의 창 추적 호출 제거 (`:233`, 한 줄)

이제 안 쓰는 값이고, **`auto_close=true` 인 파일마다 여는 데 4초가 더 걸린다.**
`find_opened_window()` 자체는 테스트가 참조하므로 **지우지 않고 호출만 뺀다.**

## 같이 고쳐야 하는 것

`tests/test_external_app.py` 3개 — 지금 **옛 동작을 고정하고 있어** 그대로 두면 깨진다.

| 테스트 | 어떻게 |
|---|---|
| `test_close_falls_back_to_pkill_without_wmctrl` (`:252`) | **의도가 뒤집혔다.** "pkill 을 부르지 않는다" 로 교체 |
| `test_close_prefers_tracked_window_without_pkill` (`:213`) | 파일명 재검색 경로로 갱신 |
| `test_open_session_tracks_new_window` (`:192`) | ③ 을 하면 삭제, 안 하면 그대로 |

## 기대 결과 — `bash QA/autorun/run.sh`

| 회차 | 지금 | 뒤 |
|---|---|---|
| 3·4 Writer/Impress 평소 | ❌ | **✅ ← 이번 목표** |
| 5 gedit 선점 · 9 LO 떠 있음 · 10 창 재사용 | ❌ | ✅ |
| 11 저장 안 한 변경 | ❌ | **❌ 그대로** |
| 12 `auto_close=false` · 부수피해 | ✅ | ✅ 유지 |

매트릭스 `H7`·`H11`·`H12`·`H15` 가 닫히고 **`H13`(저장 대화상자) 하나가 남는다.**

## 범위 밖 — 하지 않는 것

- **저장 안 한 문서**(H13). `wmctrl -ic` 는 × 버튼과 같아 저장 대화상자에 막힌다.
  자동저장(UNO API)이 선행이고, 그건 `plans/PLAN_자동저장_및_사각지대_2026-08-23.md` 다.
- 유예 팝업 후 프로세스 종료(3단계 닫기). **①②만으로 목표가 달성되므로 미룬다.**
- Wayland 대응 — `wmctrl` 이 원리상 안 된다. X11 전제는 그대로 둔다.

## 진행 순서

1. `src/external_app.py` ①② 수정 — **규칙 13 대상, 보여주고 승인받은 뒤 적용**
2. `tests/test_external_app.py` 3개 갱신 → 사용자가 `make test-python` 실행
3. 사용자가 `bash QA/autorun/run.sh --only 3,4,11` 실행 (5분)
4. 결과대로 `QA/테스트_매트릭스.md`(H7·H11·H12·H15) ·
   `QA/autorun/결과_및_다음단계.md` · `CLAUDE.md` 갱신

**분량은 `external_app.py` 40줄 안쪽이다.**
