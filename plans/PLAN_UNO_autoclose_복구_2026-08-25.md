# 계획 — UNO auto_close 복구 (2026-08-25)

## 목표

팀원이 넣은 **UNO 기반 "저장 후 조용히 닫기"** 를 실제로 동작하게 만든다.
설계는 바꾸지 않는다. **깨진 곳을 되돌리고, UNO 가 붙을 조건만 만들어 준다.**

## 진단 한 줄

**UNO 추가 자체는 맞다. 병합하면서 폴백 경로가 옛 코드로 되돌아갔다.**
`close_auto_run_process()` 에서 `targets = find_windows_for_file(...)` 두 줄이 사라지고
`window_id`(항상 `None`) 방식이 되살아났는데, `targets` 를 쓰는 뒷부분은 남아 있다
(`:434`, `:451`, `:457`) → **NameError**. UNO 는 리스너가 없어 항상 실패하므로
**모든 확장자가 이 깨진 폴백으로 떨어진다.**

## 고칠 것 — 네 곳, ~20줄

### ① `import uno` 를 지연 임포트로 (`:1`)

최상단 `import uno` 삭제 → `save_and_close_libreoffice_document()` 안 `try` 블록 첫 줄로 이동.

**이유**: `python3-uno` 는 시스템 패키지(`pip` 불가)다. 없는 PC 에서 모듈 전체가 ImportError 로
죽어 **auto_close 뿐 아니라 auto_run 과 팝업까지 전부 못 쓴다.** `tests/test_external_app.py` 도
파일을 직접 exec 하므로 같이 깨진다. 지연 임포트하면 UNO 만 실패하고 폴백으로 간다.

### ② 폴백 복구 (`:415-430` 교체)

`session`/`process` 를 꺼내는 부분(`:416-421`)은 남기고, `window_id` 관련만 교체한다.

```python
# 삭제: window_id 추출(:418, :421), window_closed / wmctrl 블록(:423-430)
# 신설:
targets = find_windows_for_file(file_path)
for w in targets:
    if shutil.which("wmctrl"):
        subprocess.run(["wmctrl", "-ic", w["window_id"]],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
```

`find_windows_for_file()` (`:198`) 은 이미 파일에 있다 — **호출부만 되살리면 된다.**
아래 `remaining` 재확인 루프(`:432-439`)와 로그(`:451-457`)는 그대로 쓴다.

### ③ close 호출을 try/except 로 (`:599`)

```python
if policy.get("auto_close"):
    try:
        close_auto_run_process(registry_obj, registry_key)
    except Exception as e:
        print(f"[auto_close failed] {file_path}: {e}")
```

**이유**: `context_monitor_thread` 에서 auto_run 쪽(`:585`)만 감싸여 있고 close 는 맨몸이다.
close 가 한 번 터지면 **감시 스레드가 죽어 auto_run 도 그 뒤로 영영 안 돈다.**

### ④ UNO 리스너 기동 (`main()`, `:663` 뒤)

```python
# LibreOffice 는 단일 인스턴스라, 먼저 리스너를 띄워 두면 이후 xdg-open 으로 연
# 문서도 같은 인스턴스에 들어와 UNO 로 잡힌다.
def start_uno_listener():
    if not shutil.which("soffice"):
        return
    subprocess.Popen(
        ["soffice", "--accept=socket,host=127.0.0.1,port=2002;urp;",
         "--norestore", "--nologo", "--nodefault"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
```

**`--headless` 를 쓰면 안 된다.** LibreOffice 는 단일 인스턴스라, headless 로 먼저 띄우면
이후 `xdg-open` 으로 연 문서가 그 인스턴스에 붙어 **창이 화면에 안 뜬다** — auto_run 이 무력화된다.
`--nodefault` 는 리스너만 열고 Start Center 를 안 띄우며, 이후 문서는 정상적으로 GUI 로 열린다.

`open_auto_run_session()` 은 **손대지 않는다** — `xdg-open` 그대로 두는 것이 수정 범위가 작다.

### ④-2 리스너 생존 확인 후 재기동 (~12줄)

`doc.close(True)` 로 **마지막 문서를 닫으면 `soffice` 가 같이 종료되어 리스너도 사라진다.**
그러면 두 번째 auto_close 부터 UNO 가 안 붙는다. 포트에 직접 붙어 보고, 죽었으면 다시 띄운다.

```python
def ensure_uno_listener(port=2002):
    """리스너가 살아 있으면 그대로, 죽었으면 다시 띄운다."""
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.settimeout(0.3)
    try:
        probe.connect(("127.0.0.1", port))
        return True          # 살아 있다
    except OSError:
        start_uno_listener()
        time.sleep(2)        # 기동 대기
        return False
    finally:
        probe.close()
```

`save_and_close_libreoffice_document()` 맨 앞에서 호출한다.
`main()` 의 선점 기동은 그대로 둔다 — **사용자가 LibreOffice 를 먼저 열어 버리면
그 뒤로는 재기동해도 리스너가 안 붙기 때문이다**(단일 인스턴스).

## 하지 않을 것

- **xattr 복구 로직(`:341-357`)은 그대로 둔다.** 마운트 경로의 `user.cafs.policy` setxattr 은
  데몬이 무조건 `-EACCES` 로 막으므로(`fuse_passthrough.c:1549`) 지금 코드는 로그만 남기고
  아무 일도 안 한다. **해가 없다.** `store()` 후 정책이 실제로 날아가는지 먼저 확인하고,
  날아가면 백업 경로(`/tmp/fuse_root/...`)로 쓰는 별도 수정을 한다.
- `legacy_context_monitor_thread()` (`:528`) 는 `main()` 에서 호출하지 않는다 — 건드리지 않는다.
- `find_opened_window()` (`:221`) 는 미사용이지만 남겨 둔다.

## 남는 한계 (수정 대상 아님, 알고 있을 것)

| 상황 | 결과 |
|---|---|
| 사용자가 LibreOffice 를 **먼저** 열어 둠 | 단일 인스턴스라 리스너가 안 붙음 → ②의 폴백으로 감 |
| `auto_run` + `read_only` 동시 적용 | `store()` 를 데몬이 막음 → 저장 실패 → 대화상자가 다시 뜸 |
| `.pdf` / `.txt` | UNO 대상 아님 → 항상 ②의 `wmctrl` 경로 |
| 포트 2002 | 같은 PC 의 다른 프로세스도 접속 가능. 데모 편의상 수용 |
| `store()` 가 대화상자에 막힘 | UNO 호출에 **타임아웃이 없어** 감시 스레드가 멈춘다. ③의 try/except 로도 못 막는다 |
| 리스너가 죽음 | ④-2 로 재기동한다. 단 사용자가 LO 를 먼저 열어 둔 경우는 재기동해도 안 붙는다 |

## 검증

1. `python3 -m py_compile src/external_app.py` — NameError 는 못 잡지만 문법은 확인
2. `make test-python` — `tests/test_external_app.py` 가 다시 도는지 (①의 효과)
3. `bash QA/autorun/run.sh` — auto_run/auto_close 13 조건 (X11 필요)
4. 수동: `.pptx` 를 auto_run 으로 열고 **내용을 고친 뒤** 문맥 이탈
   → 대화상자 없이 저장되고 닫히면 성공
5. 수동: `.txt` 로 같은 절차 → ②의 폴백으로 닫히면 성공

## 순서

**①②③ 을 먼저 한다** — 이것만으로 "예전처럼" 은 돌아간다.
**④ 는 그 위에** 팀원이 노린 "저장 후 조용히 닫기" 를 얹는 것이다.
파일이 하나뿐이므로 ①~④ 를 한 번에 보여주고 승인받아 적용한다.
