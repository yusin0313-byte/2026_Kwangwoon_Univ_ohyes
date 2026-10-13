# auto_run 마운트 경로(N2) — 자동 검사 원문 (2026-10-13 18:15~18:33, 우분투 VM)

관련: `plans/PLAN_auto_run_마운트경로_2026-10-13.md`, 매트릭스 `H21`~`H23`.

**주의 — `make qa-autorun` 은 데몬 없이 돌아 `CAAFS_MOUNT_DIR` 이 없다.** 그래서 이 결과는 **백킹 폴백 경로**의
검증이다. 마운트로 여는 경로 자체는 `QA/수동_체크리스트.md` §7-5 로 따로 본다.
그래도 14·15 회차에서 새 저장 경로(`storeToURL` → 백킹, 필터, 정책 복구)와 UNO 타임아웃 래퍼는 실제로 탔다.

## 1. `make test-python` — 193건 OK

새로 넣은 `MountPathOpenTests` 10건 부분만 옮긴다(나머지 183건도 전부 ok).

```
test_open_session_uses_mount_path (test_external_app.MountPathOpenTests) ... ok
test_refresh_skips_libreoffice_lock_file (test_external_app.MountPathOpenTests) ... ok
test_remove_stale_lock_file (test_external_app.MountPathOpenTests) ... [auto_close] 잠금 파일 정리: /tmp/tmpk4pte4j2/.~lock.a.pptx#
ok
test_save_and_close_writes_backing_and_restores_policy (test_external_app.MountPathOpenTests) ... [auto_save] saving to backing: /mnt/caafs_backing/a.pptx
[auto_save] saved: /mnt/caafs_backing/a.pptx
[auto_save] modified after store: True
[auto_save] policy restored: /mnt/caafs_backing/a.pptx
[auto_close] UNO closing: /mnt/caafs_backing/a.pptx
[auto_close] UNO closed: /mnt/caafs_backing/a.pptx
ok
test_store_falls_back_to_extension_filter (test_external_app.MountPathOpenTests) ... ok
test_store_uses_original_filter_and_backing_url (test_external_app.MountPathOpenTests) ... ok
test_to_view_path_maps_backing_to_mount (test_external_app.MountPathOpenTests) ... ok
test_to_view_path_outside_root_is_unchanged (test_external_app.MountPathOpenTests) ... ok
test_to_view_path_without_mount_keeps_backing (test_external_app.MountPathOpenTests) ... ok
test_uno_timeout_does_not_block_and_skips_while_stuck (test_external_app.MountPathOpenTests) ... [auto_close] UNO 응답 없음(0.05초) — 대화상자에 막힌 것으로 본다: /a.pptx
[auto_close] 이전 UNO 작업이 아직 막혀 있다 — UNO 를 건너뛴다: /b.pptx
ok

----------------------------------------------------------------------
Ran 193 tests in 2.659s

OK
```

(`modified after store: True` 는 가짜 문서 객체(mock)의 반환값이라 의미 없다. 실제 LO 에서는 아래 14·15 처럼 `False`)

## 2. `make qa-autorun` — PASS 54 / FAIL 2 / N/A 4

```
  #   조합                     거짓양성 auto_run  auto_close  부수피해
  --------------------------------------------------------------------------
  1   clean/-/txt                PASS      PASS      PASS        PASS
  2   clean/-/pdf                PASS      PASS      PASS        PASS
  3   clean/cold/docx            PASS      PASS      PASS        PASS
  4   clean/cold/pptx            PASS      PASS      PASS        PASS
  5   preopen/-/txt              PASS      N/A       PASS        PASS
  6   preopen/-/pdf              PASS      N/A       PASS        PASS
  7   preopen/cold/docx          PASS      N/A       PASS        PASS
  8   preopen/cold/pptx          PASS      N/A       PASS        PASS
  9   clean/linger/docx          PASS      PASS      PASS        PASS
  10  clean/warm/docx            PASS      PASS      PASS        FAIL
      기존 빈 창을 재사용해 열렸다 / 무관한 창 1개가 죽었다
  12  clean/-/txt(close=false)   PASS      PASS      PASS        PASS
  13  clean/-/txt(재진입)     PASS      PASS      PASS        PASS
  11  clean/-/txt(수정)        PASS      PASS      FAIL        PASS
      저장 대화상자가 떠서 창이 남았다
  14  clean/cold/docx(수정)    PASS      PASS      PASS        PASS
  15  clean/cold/pptx(수정)    PASS      PASS      PASS        PASS
```

### 회차 10 — `clean/warm/docx` (부수 피해 FAIL)

```
  [o] soffice 창 확인 — 웜 상태
  …
  기존 창을 재사용해 열렸다 (새 창이 안 생겼다)
  [o] 열림: 0x0340009a [libreoffice.libreoffice-writer] probe_doc.docx - LibreOffice Writer
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료
  [o] 1 개 전부 닫힘
  [x] 무관한 창이 죽었다: 0x0340009a [libreoffice.libreoffice-writer] Untitled 1 - LibreOffice Writer

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_save] no changes: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_save] policy restored: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_close] UNO closing: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_close] UNO closed: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_run reset] /tmp/fuse_root/autorun_29903/probe_doc.docx
```

"죽은 창" `0x0340009a` 는 **문서를 열 때 재사용된 바로 그 창**이다(열림 줄과 같은 ID). 빈 `Untitled 1` 은 열 때
이미 문서로 바뀌었고, 닫기는 그 문서 창을 닫은 것이다. 판정 스크립트가 재사용 창을 부수 피해에서 빼지 않아
생긴 것으로 보인다 — 다만 2026-10-10 실행에서는 10 번이 통과했으므로 **이번 변경과 무관한지 재현 확인 필요**.

### 회차 11 — `clean/-/txt(수정)` (기존 결함 #5, gedit)

```
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_29903/probe_memo.txt
    [auto_close] 닫히지 않았다 — 창 1개 남음 (저장 대화상자로 막혔을 수 있다): /tmp/fuse_root/autorun_29903/probe_memo.txt
    [auto_run reset] /tmp/fuse_root/autorun_29903/probe_memo.txt
```

### 회차 14·15 — 새 저장 경로(`storeToURL`)가 실제로 탔다

```
회차 14 — clean/cold/docx(수정)
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_save] saving to backing: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_save] saved: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_save] modified after store: False
    [auto_save] policy restored: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_close] UNO closing: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_close] UNO closed: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/autorun_29903/probe_doc.docx
    [auto_run reset] /tmp/fuse_root/autorun_29903/probe_doc.docx

회차 15 — clean/cold/pptx(수정)
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_29903/probe_slides.pptx
    [auto_save] saving to backing: /tmp/fuse_root/autorun_29903/probe_slides.pptx
    [auto_save] saved: /tmp/fuse_root/autorun_29903/probe_slides.pptx
    [auto_save] modified after store: False
    [auto_save] policy restored: /tmp/fuse_root/autorun_29903/probe_slides.pptx
    [auto_close] UNO closing: /tmp/fuse_root/autorun_29903/probe_slides.pptx
    [auto_close] UNO closed: /tmp/fuse_root/autorun_29903/probe_slides.pptx
    [auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/autorun_29903/probe_slides.pptx
    [auto_run reset] /tmp/fuse_root/autorun_29903/probe_slides.pptx
```

원본 리포트: VM 의 `QA/.last_autorun.md`, 로그 `QA/.autorun/run/external_app.log`.

## 3. 회차 10 재현 — 수정 전·후 코드 둘 다 같은 FAIL (18:36~18:41)

| 코드 | 결과 | 재사용된 창 = "죽은 창" |
|---|---|---|
| 새 코드(`src/external_app.py`) | 부수피해 FAIL | `0x0340009f` = `0x0340009f` |
| 수정 전(`Claude/1013_2/src/external_app.py`) | 부수피해 FAIL | `0x03400098` = `0x03400098` |

```
기존 창을 재사용해 열렸다 (새 창이 안 생겼다)
[o] 열림: 0x03400098 [libreoffice.libreoffice-writer] probe_doc.docx - LibreOffice Writer
…
[x] 무관한 창이 죽었다: 0x03400098 [libreoffice.libreoffice-writer] Untitled 1 - LibreOffice Writer
```

→ **이번 변경과 무관하다.** LO 가 웜 상태의 빈 `Untitled 1` 창을 재사용해 문서를 열고, 자동 닫기가 그 문서 창을 닫은 것을
판정이 "기준선에 있던 창이 사라짐" 으로 센다(`QA/autorun/run.sh` 판정 3 이 재사용 창 `REUSED_IDS` 를 빼지 않음).
빈 `Untitled 1` 은 **열 때 LO 가 이미 문서로 바꿨으므로** 자동 닫기가 사용자 창을 죽인 것은 아니다.
