# PLAN — `auto_run` 을 마운트 경로로 열기 (N2) + 자동 닫기 저장 경로 정리

작성 2026-10-13. 현황 문서 `기타/미해결_현황_2026-09-30.md` N2·N41.
(2026-10-13 — 마운트로 열기로 결정·구현·우분투 확인(`H21`~`H23` ✅, 원문 `테스트결과/10131848/`). 구현 중 추가: 재스캔이 `.~lock.*` 를 건너뛴다 — `copy_hint` 가 잠금 파일에 auto_run 정책을 붙이면 따로 열리기 때문)

## 1. 큰 틀

### 목표
`auto_run` 으로 연 문서도 FUSE 데몬을 거치게 해서, 마운트에서 연 문서와 같은 보호를 받게 한다.
그 대가로 생기는 "이탈 시 저장 실패" 를 함께 막는다.

### 지금 문제 (백킹 경로로 열어서 생기는 것)
`external_app.py` 가 `xdg-open /tmp/fuse_root/…`(백킹)으로 연다(`:419`, `:933`). 데몬을 안 거쳐서

| # | 문제 | 근거 |
|---|---|---|
| ① | 직접 Ctrl+S 하면 정책 소실 → `refresh_registry()` 가 로그 없이 창을 닫음 | 2026-10-13 실측 `테스트결과/10131450/`. 마운트 쪽은 `E33` 으로 해결됐지만 백킹은 안 탄다 |
| ② | 같이 건 `read_only`/`deny` 가 열린 문서에 안 걸림 | 코드 경로 |
| ③ | 폴더 `auto_run` 이 백킹 폴더를 노틸러스로 연다 — 숨긴 파일까지 보임 | `refresh_registry()` `:123` |
| ④ | 최근 문서 목록에 백킹 경로가 남음 | 추정, 미확인 |

### 마운트로 바꾸면 새로 생기는 것
이탈한 순간 그 파일에 쓰기를 막는 판정이 걸리면(파일·부모 폴더의 `deny`/`read_only` mismatch, 또는 감지기 정지로 `CONTEXT_TIMEOUT`)
데몬이 0.2초 안에 막고, 자동 닫기의 `doc.store()`(최대 10초 뒤)가 마운트에 쓰다 실패 → 저장 대화상자 → 창이 남고 수정 내용 미저장.

### 접근
| 단계 | 내용 |
|---|---|
| A | 여는 경로만 마운트로. 정책 스캔·백업·복구는 백킹 그대로 |
| B | 자동 닫기 저장을 `doc.store()` → `doc.storeToURL(백킹 경로, 원래 필터)` 로. 데몬을 안 거쳐 이탈 후에도 저장된다 |
| C | UNO 호출에 타임아웃 — 모달 대화상자 때문에 감시 스레드 전체가 멈추지 않게 |
| D | 닫은 뒤 백킹에 남은 LibreOffice 잠금 파일 정리 |

기각한 안: LibreOffice pid 예외(단일 인스턴스라 모든 LO 쓰기가 뚫림, 범위를 좁히면 데몬 수정 + 새 통신 채널로 1~2일),
이탈 직후 유예(그 사이 아무 프로세스나 씀), 저장 없이 닫기(수정 내용 손실 — B 가 우분투에서 안 될 때의 대안으로만 둔다).

## 2. 디테일

### A. 여는 경로만 마운트로 (`src/external_app.py`, `test.sh`)
- 상수 `VIEW_ROOT = os.environ.get("CAAFS_MOUNT_DIR")` 와 `to_view_path(backing_path)` 추가
  - `MOUNT_POINT`(백킹, 이름은 그대로) 기준 상대 경로를 `VIEW_ROOT` 아래로 바꾼다
  - **`CAAFS_MOUNT_DIR` 이 없으면 백킹 경로를 그대로 쓴다**(지금 동작) + 시작할 때 경고 한 줄.
    `QA/autorun/run.sh` 는 데몬 없이 돌기 때문에(`run.sh:18`) 이 폴백이 있어야 안 깨진다
- 마운트 경로를 쓰는 곳은 둘뿐 — `open_auto_run_session()` 의 `xdg-open`, UNO 에서 문서를 찾을 때의 비교 경로(`save_and_close_libreoffice_document()` `:517`)
- 백킹 그대로 두는 곳 — 레지스트리 스캔(마운트에선 정책 xattr 이 숨겨짐, `E32`), 정책 백업 `:482`·복구 `:551`, 창 찾기(파일명 기준이라 무관)
- `legacy_context_monitor_thread()`(`:965`) 는 미사용이라 건드리지 않는다
- `test.sh:316` external_app 실행 줄에 `CAAFS_MOUNT_DIR='$MOUNT_DIR'` 추가

### B. 자동 닫기 저장을 `storeToURL` 로 (`save_and_close_libreoffice_document()`)
```
if doc.isModified():
    filter = doc.getArgs() 의 FilterName            ← 열 때 쓴 필터 그대로(형식 안 바뀜)
             비어 있으면 확장자별 기본값(pptx/docx 둘)
    doc.storeToURL(백킹 URL, FilterName=filter, Overwrite=True)
restore_policy_xattr(백킹, 백업)                    ← 기존 코드
doc.setModified(False)                              ← 안 하면 close 때 "저장?" 대화상자
doc.close(True)
```
- `storeToURL` 은 문서 위치(마운트)를 안 바꾸고 내용만 지정 위치에 쓴다. 쓰는 주체는 `soffice.bin`, 데몬을 안 타는 이유는 경로가 백킹이라서
- 로그 `[auto_save] stored to backing: …` — 이 쓰기는 `fuse_log.txt` 에 안 남으므로 external_app 쪽에 남긴다
- 의도된 우회: 이탈 후 최대 10초 사이 문맥 밖에서 고친 내용도 같이 저장된다. 수용(문서화)
- `CAAFS_MOUNT_DIR` 이 없으면(A 폴백) 문서 위치가 이미 백킹이므로 결과는 `store()` 와 같다

### C. UNO 타임아웃
- `save_and_close_libreoffice_document()` 호출을 별도 스레드로 돌리고 `join(timeout)`(제안 15초 — 큰 pptx 저장 시간 고려, 우분투에서 조정)
- 넘으면 "[auto_close] UNO 응답 없음" 로그 후 포기하고 감시 루프 계속. 스레드는 daemon 으로 두어 종료를 막지 않게
- **파이썬은 스레드를 강제로 죽일 수 없다** — 멈춘 스레드는 대화상자가 닫힐 때까지 그대로 남는다. 그래서
  - 멈춘 작업자가 살아 있는 동안은 새 UNO 호출을 하지 않는다(같은 브리지에 또 걸려 스레드가 쌓인다).
    그 사이 닫기 요청은 `wmctrl` 폴백으로 넘기고 로그를 남긴다
  - 작업자가 끝나면(사용자가 대화상자를 닫으면) 다시 UNO 를 쓴다
- 대안: UNO 저장을 **별도 프로세스**(작은 파이썬 스크립트)로 돌리고 `subprocess.run(timeout=)` — 넘으면 프로세스를 죽일 수 있어 깔끔하다.
  대신 파일 하나가 늘고 인자 전달·`python3-uno` 경로 확인이 필요하다. 스레드 방식으로 먼저 하고, 우분투에서 스레드가 쌓이면 바꾼다
- 지금 `store()` 에도 있는 위험(CLAUDE.md "UNO 호출에는 타임아웃이 없다")이라 A 와 무관하게 이득

### D. 잠금 파일 정리
- `doc.close()` 성공 뒤 백킹의 `<폴더>/.~lock.<파일명>#` 이 남아 있으면 `os.remove`
- 마운트로 열면 LO 는 잠금 파일 삭제를 마운트로 시도하고, 폴더 `deny` 상속 중이면 막혀 남는다 → 다음 열기 때 "사용 중" 대화상자
- 문서가 닫힌 뒤라 필요 없는 파일이고, 백킹에서 지워 데몬에 안 막힌다. 없으면 아무것도 안 함, 실패는 로그만
- UNO 경로(pptx/docx)에만 붙인다. `wmctrl` 폴백은 창이 실제로 닫혔는지 모르므로 건드리지 않는다

### 테스트 (`tests/test_external_app.py`)
1. `to_view_path` — 마운트 설정 시 변환 / 미설정 시 그대로 / 루트 밖 경로는 그대로
2. `open_auto_run_session` 이 마운트 경로로 `xdg-open` 하는지(`subprocess.Popen` mock)
3. 가짜 UNO 문서(`getArgs`·`isModified`·`storeToURL`·`setModified`·`close` mock)
   - 수정됨 → `storeToURL` 이 백킹 URL·원래 필터로 불림, `store()` 는 안 불림
   - 필터가 비면 확장자 기본값
   - 정책 복구가 백킹 경로로 불림
4. 타임아웃 — 멈추는 가짜 함수로 감시 루프가 시간 안에 돌아오는지
5. 잠금 파일 — 닫은 뒤 있으면 지움 / 없으면 무시

### 우분투 확인
- `make test-python`
- `make qa-autorun` — 폴백 경로(데몬 없음)로 기존 15조건 그대로인지
- 손 확인 (`./test.sh run`)
  1. `auto_run` 만 건 `.pptx` — 열림 경로가 `/tmp/fuse_mount`(LibreOffice 파일 → 속성), 수정·Ctrl+S 후 정책 유지·`[POLICY_KEEP]`
  2. `auto_run` + `deny mismatch` `.pptx`·`.docx` — 수정 후 문맥 이탈 → 창 닫힘, 백킹 파일에 수정 반영, 정책 유지, 잠금 파일 없음
  3. `auto_run` + `read_only` 같은 조건 — 열린 문서 저장이 막히는지(②)
  4. 폴더 `auto_run` — 노틸러스가 마운트를 여는지(③)

### 수정 파일
| 파일 | 내용 |
|---|---|
| `src/external_app.py` | A·B·C·D |
| `test.sh` | `CAAFS_MOUNT_DIR` 전달 |
| `tests/test_external_app.py` | 위 5묶음 |
| `QA/테스트_매트릭스.md` | H 그룹 항목(마운트로 열기·이탈 시 저장·잠금 파일) |
| `QA/수동_체크리스트.md` | 손 확인 1~4 |
| `CLAUDE.md` | `auto_run` 절의 "여는 경로도 백킹" 문단 갱신 |
| `기타/미해결_현황_2026-09-30.md` | N2·N41 상태 |

### 주의
- 코드 수정은 파일마다 변경안 → 승인 → 적용(CLAUDE.md 규칙 13). `.sh` 는 CRLF 제거
- `storeToURL` 필터·백킹 저장 후 xattr 동작은 우분투에서만 확인 가능 — B 가 안 되면 "저장 없이 닫기" 로 내린다(사용자 확인 후)
- gedit 등 UNO 아닌 편집기의 자동 닫기 실패(#5)는 범위 밖
- 비용: 코드 약 100줄 + 테스트 약 80줄, 반나절~하루
