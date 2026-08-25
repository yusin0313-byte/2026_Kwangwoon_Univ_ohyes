# auto_close 가 문서 창을 못 찾는다 (원래 제목: 미리 열어두면 못 닫음)

> **2026-08-25 해결.** 열 때 창을 기억하지 않고 **닫을 때 파일명으로 다시 찾는다**
> (`external_app.py` `find_windows_for_file()`). `.docx`/`.pptx`·선점·웜 회차가 전부 PASS
> (`테스트결과/08252156/`). **남은 것은 저장 안 한 문서 하나**(H13) — 저장 대화상자는
> 창 조작으로 못 넘어가고 자동저장이 필요하다.

2026-08-18 수동 QA §7 에서 관측. **2026-08-20 원인 확정** —
`QA/tools/auto_close_probe.sh` 로 하드웨어 없이 재현했다.

> **2026-08-23 갱신 — 문제가 처음 본 것보다 넓다.**
> "미리 열어둔 경우"만이 아니라 **LibreOffice 는 평소 경로에서도 실패한다.**
> 실패 방식이 셋이고 뿌리는 하나 — "새로 생긴 창으로 대상을 찾는다"는 전제다.
> 아래 2026-08-23 절이 정본이다. 그 위의 2026-08-20 기록은 첫 관측으로 남긴다.
> (당시 쓰던 `QA/tools/auto_close_probe.sh` 는 폐기되고 `QA/autorun/` 으로 재설계됐다)

> **한 줄 요약**
> 단일 인스턴스 앱(gedit·LibreOffice)은 **같은 파일이 이미 열려 있으면 새 창을
> 만들지 않는다.** 그래서 `find_opened_window()` 의 후보가 0 이 되고,
> `window_id = None` 인 채로 `pkill -f <경로>` 폴백까지 내려가는데 그 `pkill`
> 도 아무것도 못 죽인다. **결국 조용히 끝난다.**

## 본 것

| 순서 | 한 것 | 결과 |
|---|---|---|
| 1 | USB 꽂기 → auto_run 이 파일을 연다 | 창 1개 |
| 2 | USB 빼기 | **창이 닫힌다** (PASS) |
| 3 | 같은 파일을 **먼저 직접 연다** → USB 꽂기 | 창 2개 |
| 4 | USB 빼기 | **창 2개 그대로.** 포커스만 바뀜 |

3~4 만 실패한다. 즉 **평소엔 닫히는데, 사용자가 같은 파일을 이미 열어둔 상태에서만
자기가 연 창도 못 닫는다.**

## 2026-08-20 실측 — 확정

`bash QA/tools/auto_close_probe.sh` (USB 없이 `fake_context.py` 로 문맥 주입).
대상은 `.txt`, 앱은 gedit.

| 시나리오 | 열림 | 닫힘 | `[auto_close]` 줄 |
|---|---|---|---|
| `A_clean` (평소) | 1 | 1 | `closed via window 0x02e000f8` |
| `B_preopen` (미리 열어둠) | **0** | 0 | `closed via process fallback` |

`B_preopen` 의 로그 3줄이 전부를 말한다.

```
[auto_run] context matched, opening: .../자동실행_대상.txt      ← xdg-open 은 불렸다
[auto_close] closed via process fallback: .../자동실행_대상.txt  ← 창을 못 찾았다
[auto_run reset] .../자동실행_대상.txt
```

**창은 하나도 새로 생기지 않았다.** 미리 열어둔 gedit 창(`0x02e000f8`)이
포커스만 받았다. 그리고 `pkill -f <경로>` 가 돌았는데도 그 창은 살아남았다.

### 확정된 메커니즘

```
사용자가 파일을 먼저 연다
        ↓
문맥 진입 → external_app 이 xdg-open 호출
        ↓
gedit 은 단일 인스턴스 + 그 파일이 이미 열려 있음
   → 새 창을 안 만들고 기존 창을 raise 만 한다
        ↓
find_opened_window(): previous_windows 대비 새 창 = 0 개
   → title_matches 0, pid_matches 0, candidates 0
   → 4 초 기다리다 None 반환                        (external_app.py:226)
        ↓
window_id = None 으로 세션 저장
        ↓
문맥 이탈 → close_auto_run_process()
   → window_id 가 없으니 wmctrl 을 아예 안 부른다   (external_app.py:259)
   → pkill -f <파일경로> 폴백                        (external_app.py:271)
        ↓
그 gedit 프로세스의 cmdline 에는 파일 경로가 없다
   (xdg-open 이 D-Bus/gio 로 넘겼고, 앱은 --gapplication-service 로 떠 있다)
   → pkill 이 아무것도 못 죽인다
        ↓
아무 일도 일어나지 않고 조용히 끝난다
```

**A_clean 이 통과하는 이유도 같이 설명된다** — 그땐 gedit 이 안 떠 있어서
새 창이 실제로 생기고, 제목 매칭이 성공해 `window_id` 가 잡힌다.

### 부수적으로 확정된 것

- `pid_matches` 갈래(`external_app.py:222`)는 **원리상 죽은 코드**다.
  `Popen(["xdg-open", ...]).pid` 는 `xdg-open` 스크립트의 PID 이고,
  창을 가진 프로세스는 gedit/soffice 로 **PID 가 다르다.** A_clean 이
  통과한 것도 제목 매칭 덕분이지 PID 매칭 덕분이 아니다.
- `pkill -f` 폴백은 **이 사례에서 아무것도 못 죽였다.** 못 죽이는 것도 문제지만,
  cmdline 에 경로가 우연히 들어 있는 남의 프로세스는 죽일 수 있다는 위험은
  그대로다. 실효는 없고 위험만 있는 경로다.

## 2026-08-23 전 확장자 실측 — 원인이 하나가 아니다

`QA/autorun/run.sh` 로 13가지 조건을 돌렸다(하드웨어 없이). 결과는
`QA/.last_autorun.md`.

| 조건 | auto_close | 어떻게 실패하나 |
|---|---|---|
| clean + gedit(`.txt`) | **PASS** | — |
| clean + Evince(`.pdf`) | **PASS** | — |
| clean + Writer(`.docx`) | **FAIL** | 문서 창이 아닌 창을 닫는다 |
| clean + Impress(`.pptx`) | **FAIL** | 〃 |
| preopen + gedit | **FAIL** | 새 창이 없어 못 찾는다 (기존에 확정된 것) |
| preopen + Evince | **PASS** | 폴백이 먹힌다 |
| preopen + Writer / Impress (콜드) | **PASS** | 폴백이 먹힌다 |
| warm Writer | **FAIL** | 기존 빈 창을 재사용해 창 추적이 깨진다 |

**"같은 파일을 미리 열어둔 경우"만 문제인 게 아니었다.**
LibreOffice 는 평소 경로(clean)에서도 실패한다.

### 실패 방식이 셋이다

```
① 스플래시를 문서 창으로 착각  ← LibreOffice, clean
     4초 시점에 문서 창은 아직 없고 스플래시(0x…0003)만 있다
     → find_opened_window() 가 후보 1개짜리로 그걸 잡는다
     → 나중에 스플래시는 저절로 사라지고, 문서 창은 추적 대상이 아니라 남는다

② 새 창이 아예 없다            ← gedit, preopen
     단일 인스턴스라 이미 열린 파일은 새 창을 안 만든다
     → 후보 0개 → window_id = None

③ 기존 창을 재사용한다          ← LibreOffice, warm
     비어 있는 "Untitled 1" 창에 문서를 얹고 제목만 바꾼다
     → 새 창이 안 생기므로 ② 와 같은 결과
```

**셋 다 "새로 생긴 창으로 대상을 찾는다"는 전제가 깨진 것이다.**

### 그래서 4초 타임아웃은 원인이 아니다

처음엔 `find_opened_window(timeout=4)` 가 LibreOffice 콜드 스타트를 못 기다려서
실패한다고 봤다. **아니었다.** 4초 안에 창이 뜨긴 뜨는데 그게 문서 창이 아니라
스플래시다. 대기 시간을 늘리면 오히려 스플래시를 더 확실히 잡을 뿐이다.

로그가 그대로 보여준다 — 열린 문서 창과 닫은 창의 ID 가 다르다.

```
[o] 열림: 0x030000ea  probe_doc.docx - LibreOffice Writer
[auto_close] closed via window 0x02e00003          ← 문서 창이 아니다
```

### `pkill -f` 폴백이 가끔 통과하는 이유

`preopen + cold LibreOffice` 가 PASS 로 나오는데, 제대로 동작해서가 아니다.
콜드일 때는 `xdg-open` 이 `soffice <파일경로>` 로 띄우므로 cmdline 에 경로가
남아 `pkill -f <경로>` 가 우연히 맞는다. gedit(서비스형)이나 웜 상태에서는
cmdline 에 경로가 없어 아무것도 못 죽인다.

**우연히 맞는 경로를 설계로 삼을 수 없다.** 게다가 cmdline 에 그 경로가 들어
있는 남의 프로세스까지 죽인다.

### 고치는 방향

**열 때 잡아두는 방식을 버리고, 닫을 때 파일명으로 창을 다시 찾는다.**
`wmctrl -lx` 에서 제목이 그 파일을 가리키는 창을 찾으면 ①②③ 이 한 번에 풀린다.
`pkill -f` 폴백은 제거한다 — 실효는 우연이고 위험은 상시다.

**닫은 뒤에 창 목록을 다시 읽어 실제로 사라졌는지 확인한다.** ④ 는 이것 없이는
드러나지 않는다. 지금은 `wmctrl` 의 종료 코드만 보고 성공으로 기록한다.

그 위에 3단계 닫기를 얹는다.

```
① 파일명으로 창을 찾아 wmctrl -ic          (정상 닫기)
② 창 목록 재확인 → 아직 있으면
     저장 유예 팝업 "N초 후 강제 종료"      (④ 대응)
③ 유예가 끝나고도 남아 있으면
     그 PID 가 가진 창이 하나뿐일 때만 종료  (남의 문서 보호)
```

**자동저장을 넣으면 ② 단계가 대부분 불필요해진다.** 닫기 전에 저장해서
문서를 "수정 안 됨" 상태로 만들면 ① 에서 그냥 닫힌다.

### 저장 안 한 변경이 있으면 — 확인됨 (2026-08-23)

`run.sh --only 11` 로 실측했다. 창을 열고 `xdotool` 로 글자를 넣은 뒤
(저장하지 않고) 문맥에서 나갔다.

```
[o] 열림: 0x02e000f8 [gedit.Gedit] probe_memo.txt … - gedit
  창에 글자를 넣는다 (저장하지 않음)
[auto_close] closed via window 0x02e000f8      ← 창을 제대로 찾았고 닫기도 보냈다
[x] 1 개가 안 닫혔다                             ← 그런데 안 닫혔다
```

**앞의 ①②③ 과 성질이 다르다.** 창 지목은 성공했다. `wmctrl -ic` 는 창의 × 버튼과
같아서, 수정된 문서면 앱이 "저장하시겠습니까" 를 띄우고 **닫기를 거부한다.**

```
④ 닫기가 거부된다                ← 저장 안 한 변경이 있는 모든 앱
     wmctrl -ic 는 WM_DELETE_WINDOW 를 보낼 뿐, 앱이 따를 의무가 없다
     → 저장 대화상자가 뜨고 창은 그대로 남는다
     → external_app 은 wmctrl 의 종료 코드만 보고 성공으로 기록한다
```

마지막 줄이 핵심이다. **external_app 은 닫혔는지 확인하지 않는다.**
로그에 `closed via window …` 를 찍어 놓고 실제로는 안 닫혔다.
로그만 보면 정상으로 보인다 — 이번 QA 가 창 목록을 같이 안 봤으면 놓쳤을 것이다.

#### 그래서 다른 회차의 PASS 는 전부 조건부다

위 표에서 PASS 로 나온 것들은 **"문서를 열기만 하고 건드리지 않았을 때"** 성립한다.
실사용에서는 고치다가 나가는 쪽이 더 흔하다. 그 경우 앱을 가리지 않고 전부 실패한다.

**팀이 논의 중인 자동저장은 이 결함에 대한 직접적인 대응이다.**
닫기 전에 저장해서 문서를 "수정 안 됨" 상태로 만들면 ④ 가 사라진다.

---

## 어디를 봐야 하나

`external_app.py` 가 닫을 때마다 무엇으로 닫았는지 찍는다(`:275`).

```
[auto_close] closed via window 0x02: /tmp/fuse_mount/.../자동실행_대상.txt
[auto_close] closed via process fallback: ...
```

- `window 0x..` → 자기가 연 창을 지목해 `wmctrl -ic` 로 닫았다 (정상)
- `process fallback` → **창 추적 실패.** `pkill -f <파일경로>` 로 내려갔다 (`:271-273`)

관측 당시 이 줄을 안 봤다. **다음 QA 에서 이 줄부터 확인한다.**

## 의심 지점

`find_opened_window()` 는 **후보가 정확히 하나일 때만** 창을 잡는다.

```python
# external_app.py:220-227
if len(title_matches) == 1: return title_matches[0]
if len(pid_matches)   == 1: return pid_matches[0]
if len(candidates)    == 1: return candidates[0]
return None          # 4초 안에 못 고르면 포기
```

사용자가 같은 파일을 먼저 열어두면:

- gedit 류는 **단일 인스턴스**라 두 번째 `xdg-open` 이 새 프로세스를 안 만든다
  → `launcher_pid` 매칭이 깨진다
- 새 창 제목이 기존 창과 같아 `title_matches` 가 애매해질 수 있다

`window_id` 가 `None` 이면 `wmctrl` 을 아예 안 부르고 `pkill -f <경로>` 로 간다.
그런데 그 `pkill` 도 못 죽였다면(단일 인스턴스라 cmdline 에 경로가 없는 프로세스),
**아무 창도 안 닫히고 조용히 끝난다** — 관측된 그림과 맞는다.

## 다음에 할 것

1. §7 을 다시 돌리면서 `[auto_close]` 줄을 기록한다
2. `process fallback` 이면 `find_opened_window()` 가 왜 못 골랐는지 본다
   (`wmctrl -lpx` 출력을 그 순간에 같이 찍어 비교)
3. 고치는 방향: 세션에 `window_id` 가 없으면 **파일명으로 창을 다시 찾아본다.**
   지금은 열던 순간에 한 번 실패하면 끝이다

## 왜 급하지 않나

`auto_run` 은 발표 시연 항목이고, 시연에서는 사용자가 파일을 미리 열어두지 않는다.
2번 경로(평소)는 정상 동작한다. **다만 `pkill` 폴백은 남의 창을 죽일 수 있는
경로라, 여기가 폴백을 타고 있다면 §7 의 "무관한 창이 같이 죽지 않는다" 와 같은 뿌리다.**

## QA 쪽 반영 (2026-08-18)

- `QA/manual_qa.sh` §7 — `[auto_close]` 줄을 보라는 안내를 항목 앞에 넣었다.
  "내가 먼저 연 창은 안 죽는다" 의 통과 조건을 **"내 창은 살고 auto_run 창은 닫힌다"**
  로 바꿨다. 예전 문구는 내 창만 보면 돼서 이 결함을 통과시켰다
- "무관한 창이 같이 죽지 않는다" 는 **원래 사람이 할 수 없는 항목이었다.**
  예전 문구는 "터미널·브라우저를 띄워둔 채로 이탈한다 / 그것들은 멀쩡하다" 였는데,
  창을 열댓 개 띄워둔 상태에서 뭐가 사라졌는지 기억할 방법이 없다.
  이제 스크립트가 이탈 전후로 `wmctrl -l` 을 찍어 **사라진 창 목록**을 보여준다.
  사람은 그 목록만 읽는다
- "앱 종류별 확인" 도 뭘 하라는 건지 없었다. `.pdf`/`.odt` 를 폴더에 **복사만** 하면
  정책은 스크립트가 건다. 빈 파일 이름만 `.pdf` 로 바꾸면 Evince 가 안 열리므로
  진짜 파일이어야 한다는 것도 적었다
