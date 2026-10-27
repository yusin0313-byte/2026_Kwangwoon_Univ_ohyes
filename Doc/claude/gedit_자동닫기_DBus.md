# gedit 자동 닫기 — D-Bus 로 저장 후 그 탭만 닫기

`auto_close` 가 **수정된 gedit 문서**를 대화상자 없이 저장하고 닫는 방법이다.
코드는 `src/external_app.py` 의 `close_gedit_tab()`(`:530`)이고, 매트릭스 항목은 `H13` 이다.
(2026-10-18 구현·우분투 확인 — `make test-python` 207 OK, `make qa-autorun` 15회차 PASS 56 / FAIL 0.
계획서 `plans/PLAN_auto_close_gedit_저장_2026-10-18.md`)

---

## 1. 무엇이 문제였나

문맥을 벗어나면 `auto_close` 가 창을 닫는다. 예전에는 `wmctrl -ic <창>` 하나로 닫았는데,
이건 창의 × 버튼을 누르는 것과 같다.

```
문서를 고친 상태에서 × 버튼
        │
        ▼
┌─────────────────────────────┐
│ 닫기 전에 변경 사항을 저장할까요? │   ← 여기서 멈춘다. 창이 안 닫힌다
│  [저장 안 함] [취소] [저장]       │
└─────────────────────────────┘
```

LibreOffice(`.docx`/`.pptx`)는 UNO 라는 원격 조작 API 로 "저장 → 닫기" 를 시킬 수 있어서
먼저 해결됐다. gedit 에는 그런 전용 API 가 없다.

## 2. 해결 원리 — GTK 앱은 메뉴를 밖에 공개한다

gedit 는 **GTK** 로 만든 앱이다. GTK 의 기반 라이브러리인 **GLib**(그중 `GApplication`)은
앱의 메뉴 동작(저장·닫기·찾기 …)을 **D-Bus 에 자동으로 공개**한다. 인터페이스 이름은
`org.gtk.Actions` 다. gedit 개발자가 따로 만든 기능이 아니라 GTK 앱이면 기본으로 생긴다.

> **비유** — gedit 는 가게, GLib 은 가게에 기본으로 달린 **주문 창구**,
> D-Bus 는 **배달 길**, `gdbus` 는 그 길로 주문서를 보내는 **전화기**다.
> 우리(`external_app.py`)는 그 전화기로 "1번 창, 저장해 주세요" 라고 주문하는 손님이다.

```
 [external_app.py]          [gdbus 명령]           [D-Bus]              [gedit 프로세스]
  subprocess.run(...) ───→  메시지를 만들어 ───→  프로그램 간  ───→  GLib 창구(org.gtk.Actions)가
                            보낸다               메시지 통로           받아서 '저장' 메뉴 실행
```

| 역할 | 누구 | 설명 |
|---|---|---|
| 요청 | `external_app.py` | `subprocess.run` 으로 `gdbus` 명령을 실행한다 |
| 전송 도구 | `gdbus` | D-Bus 로 메시지를 보내는 GLib CLI. `curl` 이 HTTP 를 보내듯 D-Bus 를 보낸다. 우분투 기본 설치 |
| 통로 | D-Bus | 리눅스 데스크톱에서 프로그램끼리 메시지를 주고받는 서비스. 앱마다 주소가 있다(gedit = `org.gnome.gedit`) |
| 받는 창구(제공자) | gedit 안의 GLib | 메뉴 동작을 `org.gtk.Actions` 로 공개 |
| 실행 | gedit | 사용자가 메뉴에서 "저장" 을 누른 것과 똑같이 동작 |

gedit 창 하나가 받는 동작 목록은 이렇게 볼 수 있다(우분투 실측, 일부):

```
$ gdbus call --session --dest org.gnome.gedit --object-path /org/gnome/gedit/window/1 \
      --method org.gtk.Actions.List
(['sort', 'save', 'save-as', 'save-all', 'close', 'close-all', 'find', 'undo', ...],)
```

`save`·`close` 는 **지금 앞에 있는 탭 하나**에만, `save-all`·`close-all` 은 창의 탭 전부에 작동한다.

## 3. 파이썬 코드에서 명령어를 실행하는 방법

`gdbus` 같은 명령은 셸 창에서 치는 것이지만, 실제로는 `/usr/bin/gdbus` 에 있는 **실행 파일**이다.
셸이 없어도 실행할 수 있다. 파이썬의 `subprocess.run` 이 셸 대신 운영체제에
"이 프로그램을 이 인자로 실행해라" 라고 직접 요청한다.

셸에서 칠 때:

```
gdbus call --session --dest org.gnome.gedit --object-path /org/gnome/gedit/window/1 --method org.gtk.Actions.Activate save "[]" "{}"
```

파이썬 코드에서 쓸 때 — 단어 하나하나를 리스트 원소로 준다:

```python
result = subprocess.run(
    ["gdbus", "call", "--session", "--dest", "org.gnome.gedit",
     "--object-path", "/org/gnome/gedit/window/1",
     "--method", "org.gtk.Actions.Activate", "save", "[]", "{}"],
    capture_output=True, text=True, timeout=3)
result.returncode   # 0 이면 성공 (셸의 $? 와 같다)
result.stdout       # 화면에 찍혔을 출력
```

- 셸이 공백으로 단어를 나누던 일을 리스트로 미리 해 준다 — 따옴표 처리가 필요 없다
- 출력은 화면 대신 `result.stdout` 으로 받는다 — 그래서 `xprop` 출력에서 창 주소를 꺼내 쓸 수 있다
- 기존 `subprocess.Popen(["xdg-open", 경로])`(파일 열기)과 같은 원리다.
  `Popen` 은 실행만 시키고 바로 넘어가고(앱이 계속 떠 있어야 하니까),
  `run` 은 끝날 때까지 기다려 결과를 돌려준다(결과가 있어야 다음 단계로 가니까)

프로젝트 코드에서는 이 호출을 `_run_quiet()`(`:463`)로 감쌌다 — timeout 2~3초, 실패하면 `None`.
`gdbus` 호출은 다시 `_gedit_call()`(`:488`)로 묶었다:

```python
def _gedit_call(object_path, method, *args):
    """gdbus 로 gedit 에 메서드 하나를 보낸다."""
    return _run_quiet(["gdbus", "call", "--session", "--dest", GEDIT_BUS_NAME,
                       "--object-path", object_path, "--method", method,
                       *args]) is not None
```

## 4. 보조 명령

| 명령 | 무엇 | 여기서 쓰는 이유 |
|---|---|---|
| `xdg-mime` | 파일 종류별 기본 앱을 알려준다 | 이 파일을 gedit 가 열었는지 확인. gedit 가 아닌 파일에 `Open` 을 보내면 gedit 가 그 파일을 **새로 열어 버린다** |
| `xprop` | X 창에 붙은 속성을 읽는다 | 화면의 창이 gedit 의 몇 번 창인지 알아낸다 |
| `_GTK_WINDOW_OBJECT_PATH` | GTK 가 창마다 붙이는 속성 | 그 창의 D-Bus 주소(`/org/gnome/gedit/window/1`). **화면의 창과 D-Bus 의 창을 잇는 연결고리** |
| `wmctrl` | 창 목록·닫기·활성화 | 빈 창 닫기, 원래 창으로 포커스 복귀 |

```
$ xprop -id 0x02e000f8 _GTK_WINDOW_OBJECT_PATH
_GTK_WINDOW_OBJECT_PATH(UTF8_STRING) = "/org/gnome/gedit/window/1"
```

## 5. 순서 — `close_gedit_tab()`

문맥 이탈로 `close_auto_run_process()` 가 불리면, LibreOffice 처리 다음·`wmctrl` 닫기 전에 이 함수를 부른다.

```
① 기본 앱이 gedit?  ──아니오──→  기존 방식(wmctrl 로 창 닫기)
        │ 예
② 지금 활성 창 기억 (xprop -root _NET_ACTIVE_WINDOW)
③ Open(열 때와 같은 경로) ─→ 그 파일 탭이 앞으로 온다 (새 탭 안 생김)
④ 창 제목으로 창 찾기 ─→ xprop 으로 D-Bus 주소
⑤ 제목에 "*" ?  ──예──→ save ─→ "*" 가 사라질 때까지 대기(최대 2초)
⑥ close ─→ 그 탭만 닫힘. 같은 창의 다른 탭은 그대로
⑦ 마지막 탭이었으면 남는 빈 창(제목 "gedit")을 닫음
⑧ ② 의 창으로 포커스 복귀
   (③~⑥ 어디서든 실패하면 기존 방식으로 폴백)
```

핵심 부분(`:546-581`, 줄임):

```python
    # ① 그 파일 탭을 앞으로 (열 때와 같은 경로)
    uri = "file://" + url_quote(os.path.abspath(to_view_path(file_path)))
    _gedit_call(GEDIT_APP_PATH, "org.gtk.Application.Open", f"['{uri}']", "", "{}")

    # ② 창 찾기 → D-Bus 주소
    object_path = _gedit_object_path(window_id)

    # ③ "*" 가 있으면 저장 → "*" 가 사라질 때까지 대기
    if window["title"].startswith("*"):
        _gedit_call(object_path, "org.gtk.Actions.Activate", "save", "[]", "{}")
        _wait_until(saved)

    # ④ 그 탭만 닫기
    _gedit_call(object_path, "org.gtk.Actions.Activate", "close", "[]", "{}")
```

## 6. 왜 이렇게 했나 (실측 근거)

| 결정 | 근거 (2026-10-18 우분투 gedit 41) |
|---|---|
| 저장 완료를 기다린 뒤 `close` | `save` 와 `close` 를 연달아 보내면 둘 다 응답은 오는데 안 닫힌다. `save; sleep 1; close` 는 닫힌다 — `save` 는 저장을 **시작만** 하고 응답하며, 저장 중인 탭의 `close` 는 무시된다 |
| 먼저 `Open` 으로 탭 전환 | 창 제목은 **앞에 있는 탭** 이름만 보여 준다. 대상이 뒤쪽 탭이면 창을 못 찾는다. 이미 열린 파일을 같은 경로로 `Open` 하면 새 탭 없이 그 탭이 앞으로 온다 |
| `save-all`/`wmctrl` 대신 `save`/`close` | 창 전체를 닫거나 저장하면 사용자가 같은 창에 열어 둔 다른 파일까지 저장·닫힌다 |
| 빈 창 닫기 | 마지막 탭을 닫아도 gedit 는 제목 `gedit` 인 빈 창을 남긴다 |
| 포커스 복귀 | `Open` 이 gedit 창을 앞으로 끌어온다 |
| 파이썬 D-Bus 라이브러리 대신 `gdbus` 명령 | 새 의존성을 늘리지 않는다. `gdbus`·`xprop`·`xdg-mime` 은 우분투 데스크톱 기본 설치 |

## 7. 한계

- **이탈 순간 데몬이 마운트 쓰기를 막으면 저장이 실패**한다(`deny`/`read_only` mismatch, 감지기 정지).
  그러면 `close` 에서 저장 대화상자가 뜬다 — 예전과 같은 결과다. gedit 에는 LibreOffice 의
  `storeToURL` 같은 "경로를 지정해 저장" 이 없어 백킹에 직접 쓸 수 없다.
  로그에 `[auto_close] gedit 저장 확인 안 됨` 이 남는다
- `org.gtk.Actions` 는 GLib 이 "내부 구현, 바뀔 수 있음" 이라고 밝힌 인터페이스다. gedit 41(우분투 22.04) 기준이다
- 사용자가 백킹 경로 등 **다른 경로로** 같은 파일을 열었으면 `Open` 이 그 탭을 못 알아본다
  — 마운트 경로로 새 탭을 열었다가 그 탭만 닫는다

## 8. 확인 방법

| 무엇 | 명령 |
|---|---|
| 단위 테스트 | `make test-python` — `GeditTabCloseTests` |
| 자동(X11) | `bash QA/autorun/run.sh --only 11` (txt 회차만이면 `--ext txt`) |
| 손 확인 | `QA/수동_체크리스트.md` §7-2 "고친 gedit 문서는 저장된 뒤 그 탭만 닫힌다" (`QA/manual_qa.sh --from 7`) |
| 로그 | `external_app` 출력의 `[auto_close] gedit 저장됨` / `gedit 탭 닫음` |
| 손으로 D-Bus 시험 | 위 2절 `List`, 3절 `save` 명령을 터미널에서 직접 |
