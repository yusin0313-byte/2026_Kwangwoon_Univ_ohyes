# `auto_run`/`auto_close` 14·15 실측 — 2026-09-17 01:17

`bash QA/autorun/run.sh --only 14,15 --reset-lo` · x11 · 대기 15초.
**2026-09-16 에 시간 조건 파서 셋(`policy_eval.c`·`api_server.py`·`external_app.py`)을
분 단위로 되돌린 뒤 UNO 경로를 처음 돌린 것**이다(직전 실측은 2026-08-26).

## 집계

| PASS | FAIL | SKIP | N/A |
|---|---|---|---|
| 8 | **0** | 0 | 0 |

| # | 조합 | 거짓양성 | auto_run | auto_close | 부수피해 |
|---|---|---|---|---|---|
| 14 | `clean/cold/docx(수정)` | PASS | PASS | **PASS** | PASS |
| 15 | `clean/cold/pptx(수정)` | PASS | PASS | **PASS** | PASS |

**고친 `.docx`/`.pptx` 가 저장 대화상자 없이 닫힌다** — `H16`(UNO 저장 후 닫기)와
`H17`(리스너 재부착: 14 가 soffice 를 죽인 뒤 15 가 콜드에서 다시 붙음)이 그대로 돈다.

## 로그 — UNO 경로를 탄 증거

```
[auto_run] context matched, opening: …/probe_slides.pptx
[auto_save] saving: …            [auto_save] saved: …
[auto_save] modified after store: False      ← "수정됨" 이 지워졌다. 그래서 대화상자가 안 뜬다
[auto_save] policy restored: …               ← 저장하느라 푼 정책을 도로 건다
[auto_close] UNO closing: …      [auto_close] UNO closed: …
[auto_run reset] …
```

`wmctrl` 폴백이 아니라 UNO 로 닫혔다는 것이 `[auto_close] UNO closed` 로 확인된다.

## 환경 메모

- `--reset-lo` 로 LibreOffice 프로필을 치웠다 → `~/.config/libreoffice.bak.20260917_011418`.
  되돌리려면 `rm -rf ~/.config/libreoffice && mv ~/.config/libreoffice.bak.20260917_011418 ~/.config/libreoffice`
- `CHECK.sh` 는 PASS 49 / WARN 8 / FAIL 0. WARN 은 IPC 잔존물(aggregator 실행 중이면 정상),
  USB autosuspend, 기본 경로가 동글이 아닌 `ens33` 인 것 — 이 실측과 무관하다
- 문맥은 `fake_context.py` 의 가짜 USB(`device:block:QA_AUTORUN:SN_AUTORUN:sdz9`)다.
  하드웨어 없이 돌았다

## 남은 것

- **분 단위 시간 조건**과 **`connected_bt`** 로 같은 흐름(자동 실행 → 수정 → 저장·종료)을
  **손으로** 한 번 (`고칠것_우선순위.md` P1-26). 이건 `autorun` 회차가 덮지 않는다 —
  회차의 문맥 조건은 가짜 USB 하나다
