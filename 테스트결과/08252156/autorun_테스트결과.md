# auto_run / auto_close 테스트 결과 — 2026-08-25 21:56

**`external_app.py` 자동 닫기 수정 직후의 재측정**이다(`plans/PLAN_auto_close_최소수정_2026-08-25.md`).
직전 측정은 `테스트결과/08232337/`.

| | |
|---|---|
| 실행 | `bash QA/autorun/run.sh --only 3,4,5,9,10,11` |
| 일시 | 2026-08-25 21:56:31 |
| 환경 | Ubuntu VM (`ohyes-virtual-machine`), X11 세션 |
| 문맥 | 가짜 USB `device:block:QA_AUTORUN:SN_AUTORUN:sdz9` (`fake_context.py` 주입, 하드웨어 없음) |
| 작업 폴더 | `/tmp/fuse_root/autorun_21531` (실행 후 삭제됨) |
| 함께 실행 | `make test-python` → **58 tests OK** |

## 한눈에

| PASS | FAIL | SKIP | N/A |
|---|---|---|---|
| 21 | **2** | 0 | 1 |

**08-23 에 실패했던 `auto_close` 5칸 중 4칸이 PASS 로 바뀌었다.**

| # | 조합 | 08-23 | 08-25 |
|---|---|---|---|
| 3 | `clean/cold/docx` | FAIL | **PASS** |
| 4 | `clean/cold/pptx` | FAIL | **PASS** |
| 5 | `preopen/-/txt` | FAIL | **PASS** |
| 9 | `clean/linger/docx` | FAIL | **PASS** |
| 10 | `clean/warm/docx` | FAIL | **PASS** (부수피해 칸은 FAIL — 아래 참조) |
| 11 | `clean/-/txt(수정)` | FAIL | FAIL (저장 대화상자) |

## 남은 FAIL 둘

### 11번 — 저장 안 한 변경 (실제 결함, H13)

```
[auto_close] 닫히지 않았다 — 창 1개 남음 (저장 대화상자로 막혔을 수 있다): .../probe_memo.txt
```

**닫힘 검증이 작동한 증거이기도 하다.** 전에는 못 닫고도 "닫았다"고 로그를 남겼다.
해결은 자동저장(UNO API) — `plans/PLAN_자동저장_및_사각지대_2026-08-23.md`.

### 10번 부수피해 — 판정 오탐으로 보인다

```
[o] 열림:            0x03000098 [libreoffice-writer] probe_doc.docx - LibreOffice Writer
[x] 무관한 창이 죽었다: 0x03000098 [libreoffice-writer] Untitled 1 - LibreOffice Writer
```

**창 ID 가 같다.** 웜 상태의 LibreOffice 가 빈 `Untitled 1` 창에 문서를 얹어 제목만 바꾼 것이라,
문서 창과 "무관한 창"이 물리적으로 같은 창이다. 그 창을 닫는 것은 피할 수 없다.

→ **`run.sh` 의 판정 문제다.** 열 때 재사용된 창 ID 는 부수피해 집계에서 빼야 한다.
빈 `Untitled` 창이 소비되는 것 자체는 LibreOffice 의 동작이고 우리 코드가 만든 게 아니다.

## 회차별 로그 (원문)

```
회차 3 — clean/cold/docx
  [o] 열림: 0x03000098 [libreoffice.libreoffice-writer] probe_doc.docx - LibreOffice Writer
  [o] 1 개 전부 닫힘 / 부수 피해 없음
  [auto_close] closed 1 window(s): /tmp/fuse_root/autorun_21531/probe_doc.docx

회차 4 — clean/cold/pptx
  [o] 열림: 0x0300009a [libreoffice.libreoffice-impress] probe_slides.pptx - LibreOffice Impress
  [o] 1 개 전부 닫힘 / 부수 피해 없음
  [auto_close] closed 1 window(s): /tmp/fuse_root/autorun_21531/probe_slides.pptx

회차 5 — preopen/-/txt   (사용자가 미리 열어둔 파일)
  새 창 없음 — 이미 열려 있었으므로 auto_run 판정 대상 아님
  [o] 1 개 전부 닫힘 / 부수 피해 없음
  [auto_close] closed 1 window(s): /tmp/fuse_root/autorun_21531/probe_memo.txt

회차 9 — clean/linger/docx
  [!] 창을 닫자 프로세스도 죽었다 — 이 시스템엔 잔류 상태가 없다 (사실상 cold 와 동일)
  [o] 1 개 전부 닫힘 / 부수 피해 없음

회차 10 — clean/warm/docx
  [o] soffice 창 확인 — 웜 상태
  기존 창을 재사용해 열렸다 (새 창이 안 생겼다)
  [o] 1 개 전부 닫힘
  [x] 무관한 창이 죽었다: 0x03000098 ... Untitled 1 - LibreOffice Writer

회차 11 — clean/-/txt(수정)
  [o] 열림: 0x02e000f8 [gedit.Gedit] probe_memo.txt
  [o] 수정됨 — 이제 닫으려 하면 저장 여부를 물을 것이다
  [x] 1 개가 안 닫혔다 / [x] 저장 대화상자가 떠서 창이 남았다
  [o] 부수 피해 없음
```

## 이 결과로 바뀐 것

- `QA/테스트_매트릭스.md` — `H7`·`H11`·`H12`·`H15` 🟥 → ✅, `H13` 🟥 유지
- `QA/autorun/결과_및_다음단계.md` — 확장자별 결과표 갱신
- `트러블슈팅/2026-08-18_auto_close가_자기창을_못닫음.md` — 해결 표시
- 남은 일: **자동저장(11번)** 과 **`run.sh` 부수피해 판정 보정(10번)**
