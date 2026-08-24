# auto_run / auto_close 테스트 결과 — 2026-08-23 23:37

`QA/autorun/run.sh` 13회차 실행 기록 **원문**이다.
가공하지 않은 콘솔 출력과 리포트를 그대로 보존한다.

| | |
|---|---|
| 실행 | `bash QA/autorun/fixtures.sh` → `bash QA/autorun/run.sh` |
| 일시 | 2026-08-23 23:37:14 |
| 환경 | Ubuntu VM (`ohyes-virtual-machine`), X11 세션 |
| 문맥 | 가짜 USB `device:block:QA_AUTORUN:SN_AUTORUN:sdz9` (`fake_context.py` 주입, 하드웨어 없음) |
| 작업 폴더 | `/tmp/fuse_root/autorun_15614` (실행 후 삭제됨) |

## 한눈에

| PASS | FAIL | SKIP | N/A |
|---|---|---|---|
| 42 | **6** | 0 | 4 |

**FAIL 6칸은 전부 `auto_close`.** 거짓양성·`auto_run`·부수피해는 전 회차 PASS.

| 실패한 회차 | 원인 |
|---|---|
| 3 `clean/cold/docx` | 문서 창이 아닌 창(`0x03000003`)을 닫음 |
| 4 `clean/cold/pptx` | 문서 창이 아닌 창(`0x03200003`)을 닫음 |
| 5 `preopen/-/txt` | 창 추적 실패 → `pkill` 폴백 |
| 9 `clean/linger/docx` | 문서 창이 아닌 창(`0x03000003`)을 닫음 |
| 10 `clean/warm/docx` | 창 추적 실패 → `pkill` 폴백 |
| 11 `clean/-/txt(수정)` | 저장 대화상자가 떠서 창이 남음 |

확장자로 보면 — `.txt` 는 조건부, **`.pdf` 는 전부 통과**,
**`.docx`/`.pptx` 는 평소 경로(3·4번)에서 실패**한다.

> **주의 — 리포트의 「결론」 첫 줄은 틀렸다.**
> "3번(cold)·10번(warm) 모두 통과 — LibreOffice 경로는 정상이다" 라고 찍혔는데
> 같은 리포트의 표에는 3번·10번 둘 다 `FAIL` 이다.
> `run.sh` 의 결론 자동 생성 로직이 잘못됐다.
> **원문 보존을 위해 아래에는 고치지 않고 그대로 두었다. 표를 믿어라.**

해석과 대응 방향은 `QA/autorun/결과_및_다음단계.md`.

---

# 1. 콘솔 출력 원문

````
ohyes@ohyes-virtual-machine:~/2026_Kwangwoon_Univ_ohyes/QA$ ls
autorun  manual_qa.sh        수동_체크리스트.md  run_qa.sh
e2e      테스트_매트릭스.md  README.md           tools
ohyes@ohyes-virtual-machine:~/2026_Kwangwoon_Univ_ohyes/QA$ bash autorun/
fixtures.sh  README.md    run.sh       
ohyes@ohyes-virtual-machine:~/2026_Kwangwoon_Univ_ohyes/QA$ bash autorun/fixtures.sh 

사전 점검
------------------------------------------------------------
  [o] LibreOffice: /usr/bin/soffice
  [o] 출력 위치: /home/ohyes/2026_Kwangwoon_Univ_ohyes/QA/.autorun/fixtures

시험 문서 생성
------------------------------------------------------------
  probe_memo.txt — 이미 있다 (다시 만들려면 --force)
  probe_doc.docx — 이미 있다 (다시 만들려면 --force)
  probe_doc.pdf — 이미 있다 (다시 만들려면 --force)
  probe_slides.pptx — 이미 있다 (다시 만들려면 --force)

연결 프로그램 (xdg-open 이 무엇을 띄우는가)
------------------------------------------------------------
  [o] probe_memo.txt  ->  org.gnome.gedit.desktop
  [o] probe_doc.docx  ->  libreoffice-writer.desktop
  [o] probe_doc.pdf  ->  org.gnome.Evince.desktop
  [o] probe_slides.pptx  ->  libreoffice-impress.desktop

결과
------------------------------------------------------------
  [o] 시험 문서 4개 — /home/ohyes/2026_Kwangwoon_Univ_ohyes/QA/.autorun/fixtures

  다음: bash QA/autorun/run.sh --only 1     (1번 회차만 먼저 확인)
ohyes@ohyes-virtual-machine:~/2026_Kwangwoon_Univ_ohyes/QA$ bash autorun/run.sh 

사전 점검
------------------------------------------------------------
  [o] 세션: x11
  [o] 필수 명령 확인
  [o] xdotool 있음 — 11번(저장 안 한 변경) 실행 가능
  [o] context_aggregator 없음
  [o] LibreOffice 복구 상태 없음
  [o] external_app.py 중복 없음
  [o] 백업 디렉터리: /tmp/fuse_root
  [o] xattr 사용 가능
  [o] 시험 문서 준비됨

돌릴 회차 13개
   1  clean    -       probe_memo.txt     기본 경로 (대조군)
   2  clean    -       probe_doc.pdf      PDF 뷰어도 되나
   3  clean    cold    probe_doc.docx     LibreOffice 가 4초를 넘기나
   4  clean    cold    probe_slides.pptx  Impress 도 마찬가지인가
   5  preopen  -       probe_memo.txt     확정 결함 재현
   6  preopen  -       probe_doc.pdf      결함이 PDF 뷰어에도 있나
   7  preopen  cold    probe_doc.docx     결함이 Writer 에도 있나
   8  preopen  cold    probe_slides.pptx  결함이 Impress 에도 있나
   9  clean    linger  probe_doc.docx     프로세스만 남은 상태에서는
  10  clean    warm    probe_doc.docx     웜이면 되나 (3번과 비교)
  12  clean    -       probe_memo.txt     auto_close=false 면 안 닫혀야
  13  clean    -       probe_memo.txt     재진입 시 다시 열리나
  11  clean    -       probe_memo.txt     저장 안 한 변경이 있으면
  예상 소요: 약 14분 0초 (13회)

  [!] 회차 사이에 LibreOffice(soffice)를 강제 종료한다.
  [!] 저장하지 않은 문서가 열려 있으면 지금 저장해라.
  [!] 돌아가는 동안 다른 창을 열거나 닫지 마라 — 판정이 오염된다.

  계속할까? [y/N] y

기동
------------------------------------------------------------
  [o] 작업 폴더: /tmp/fuse_root/autorun_15614
  [o] api_server 기동 (pid 15626, 포트 5000)
  [o] external_app.py 기동 (pid 15632)

회차 1 — clean/-/txt   기본 경로 (대조군)
------------------------------------------------------------
  정책: r_auto1|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x02e000f8 [gedit.Gedit] probe_memo.txt (/tmp/fuse_root/autorun_15614) - gedit
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [o] 1 개 전부 닫힘
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_close] closed via window 0x02e000f8: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt

회차 2 — clean/-/pdf   PDF 뷰어도 되나
------------------------------------------------------------
  정책: r_auto2|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x02e00008 [evince.Evince] probe_doc.pdf
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [o] 1 개 전부 닫힘
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.pdf
    [auto_close] closed via window 0x02e00008: /tmp/fuse_root/autorun_15614/probe_doc.pdf
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.pdf

회차 3 — clean/cold/docx   LibreOffice 가 4초를 넘기나
------------------------------------------------------------
  정책: r_auto3|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  [o] soffice 종료 — 콜드 상태
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x03000098 [libreoffice.libreoffice-writer] probe_doc.docx - LibreOffice Writer
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [x] 1 개가 안 닫혔다
  [x] wmctrl -ic 로 안 닫혔다
  [x] 엉뚱한 창을 닫았다: 0x03000003 는 대상 문서 창이 아니다
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_close] closed via window 0x03000003: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.docx

회차 4 — clean/cold/pptx   Impress 도 마찬가지인가
------------------------------------------------------------
  정책: r_auto4|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  [o] soffice 종료 — 콜드 상태
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x0320009a [libreoffice.libreoffice-impress] probe_slides.pptx - LibreOffice Impress
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [x] 1 개가 안 닫혔다
  [x] wmctrl -ic 로 안 닫혔다
  [x] 엉뚱한 창을 닫았다: 0x03200003 는 대상 문서 창이 아니다
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_slides.pptx
    [auto_close] closed via window 0x03200003: /tmp/fuse_root/autorun_15614/probe_slides.pptx
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_slides.pptx

회차 5 — preopen/-/txt   확정 결함 재현
------------------------------------------------------------
  정책: r_auto5|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  대상 파일을 미리 연다
  [o] 미리 연 창 1 개
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  새 창 없음 — 이미 열려 있었으므로 판정 대상 아님
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [x] 1 개가 안 닫혔다
  [x] 창 추적 실패로 pkill 폴백을 탔다
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_close] closed via process fallback: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt

회차 6 — preopen/-/pdf   결함이 PDF 뷰어에도 있나
------------------------------------------------------------
  정책: r_auto6|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  대상 파일을 미리 연다
  [o] 미리 연 창 1 개
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  새 창 없음 — 이미 열려 있었으므로 판정 대상 아님
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [o] 1 개 전부 닫힘
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.pdf
    [auto_close] closed via process fallback: /tmp/fuse_root/autorun_15614/probe_doc.pdf
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.pdf

회차 7 — preopen/cold/docx   결함이 Writer 에도 있나
------------------------------------------------------------
  정책: r_auto7|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  [o] soffice 종료 — 콜드 상태
  대상 파일을 미리 연다
  [o] 미리 연 창 1 개
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  새 창 없음 — 이미 열려 있었으므로 판정 대상 아님
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [o] 1 개 전부 닫힘
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_close] closed via process fallback: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.docx

회차 8 — preopen/cold/pptx   결함이 Impress 에도 있나
------------------------------------------------------------
  정책: r_auto8|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  [o] soffice 종료 — 콜드 상태
  대상 파일을 미리 연다
  [o] 미리 연 창 1 개
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  새 창 없음 — 이미 열려 있었으므로 판정 대상 아님
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [o] 1 개 전부 닫힘
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_slides.pptx
    [auto_close] closed via process fallback: /tmp/fuse_root/autorun_15614/probe_slides.pptx
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_slides.pptx

회차 9 — clean/linger/docx   프로세스만 남은 상태에서는
------------------------------------------------------------
  정책: r_auto9|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  [!] 창을 닫자 프로세스도 죽었다 — 이 시스템엔 잔류 상태가 없다
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x0300009a [libreoffice.libreoffice-writer] probe_doc.docx - LibreOffice Writer
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [x] 1 개가 안 닫혔다
  [x] wmctrl -ic 로 안 닫혔다
  [x] 엉뚱한 창을 닫았다: 0x03000003 는 대상 문서 창이 아니다
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_close] closed via window 0x03000003: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.docx

회차 10 — clean/warm/docx   웜이면 되나 (3번과 비교)
------------------------------------------------------------
  정책: r_auto10|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  [o] soffice 창 확인 — 웜 상태
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  기존 창을 재사용해 열렸다 (새 창이 안 생겼다)
  [o] 열림: 0x03000098 [libreoffice.libreoffice-writer] probe_doc.docx - LibreOffice Writer
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [x] 1 개가 안 닫혔다
  [x] 창 추적 실패로 pkill 폴백을 탔다
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_close] closed via process fallback: /tmp/fuse_root/autorun_15614/probe_doc.docx
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.docx

회차 12 — clean/-/txt(close=false)   auto_close=false 면 안 닫혀야
------------------------------------------------------------
  정책: r_auto12|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|false
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x02e000f8 [gedit.Gedit] probe_memo.txt (/tmp/fuse_root/autorun_15614) - gedit
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [o] 안 닫힘 — 기대대로 (auto_close=false)
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt

회차 13 — clean/-/txt(재진입)   재진입 시 다시 열리나
------------------------------------------------------------
  정책: r_auto13|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x02e000f8 [gedit.Gedit] probe_memo.txt (/tmp/fuse_root/autorun_15614) - gedit
  재진입 시험 — 한 번 나갔다 다시 들어온다
  1차 이탈 … 완료      
  2차 진입 — 다시 열리나 … 완료      
  [o] 재진입 시 다시 열렸다
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [o] 1 개 전부 닫힘
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_close] closed via window 0x02e000f8: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_close] closed via window 0x02e000f8: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt

회차 11 — clean/-/txt(수정)   저장 안 한 변경이 있으면
------------------------------------------------------------
  정책: r_auto11|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true
  문맥 없이 관찰 (열리면 안 된다) … 완료      
  [o] 거짓 양성 없음
  문맥 진입 — 가짜 USB 를 꽂는다
  auto_run 을 기다린다 … 완료      
  [o] 열림: 0x02e000f8 [gedit.Gedit] probe_memo.txt (/tmp/fuse_root/autorun_15614) - gedit
  창에 글자를 넣는다 (저장하지 않음)
  [o] 수정됨 — 이제 닫으려 하면 저장 여부를 물을 것이다
  문맥 이탈 — USB 를 뺀다
  auto_close 를 기다린다 … 완료      
  [x] 1 개가 안 닫혔다
  [x] 저장 대화상자가 떠서 창이 남았다
  [o] 부수 피해 없음

  external_app 로그
    [auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_close] closed via window 0x02e000f8: /tmp/fuse_root/autorun_15614/probe_memo.txt
    [auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt
  [!] 저장 대화상자가 화면에 남아 있을 수 있다 — 직접 닫아라 (저장하지 말 것)

종합
------------------------------------------------------------
  #   조합                     거짓양성 auto_run  auto_close  부수피해
  --------------------------------------------------------------------------
  1   clean/-/txt                PASS      PASS      PASS        PASS
  2   clean/-/pdf                PASS      PASS      PASS        PASS
  3   clean/cold/docx            PASS      PASS      FAIL        PASS
      wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03000003)을 닫았다
  4   clean/cold/pptx            PASS      PASS      FAIL        PASS
      wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03200003)을 닫았다
  5   preopen/-/txt              PASS      N/A       FAIL        PASS
      창 추적 실패로 pkill 폴백을 탔다
  6   preopen/-/pdf              PASS      N/A       PASS        PASS
  7   preopen/cold/docx          PASS      N/A       PASS        PASS
  8   preopen/cold/pptx          PASS      N/A       PASS        PASS
  9   clean/linger/docx          PASS      PASS      FAIL        PASS
      wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03000003)을 닫았다
  10  clean/warm/docx            PASS      PASS      FAIL        PASS
      창 추적 실패로 pkill 폴백을 탔다
  12  clean/-/txt(close=false)   PASS      PASS      PASS        PASS
  13  clean/-/txt(재진입)     PASS      PASS      PASS        PASS
  11  clean/-/txt(수정)        PASS      PASS      FAIL        PASS
      저장 대화상자가 떠서 창이 남았다

  [x] FAIL 6칸 — 리포트의 '상세' 절에서 근거 로그를 확인해라

정리
------------------------------------------------------------
  [o] external_app.py 종료
  [o] api_server.py 종료
  [o] 문맥 비움
  [o] 작업 폴더 삭제: /tmp/fuse_root/autorun_15614
  [o] 리포트: QA/.last_autorun.md
````

---

# 2. 리포트 원문 (`QA/.last_autorun.md`)

> 원문 그대로다. 이 문서에 넣으면서 제목 단계만 한 칸씩 내렸다(`#` → `##`).
> 다음 실행 때 `QA/.last_autorun.md` 는 덮어써지므로 여기에 보존한다.

## auto_run / auto_close 실측 리포트

- 일시: 2026-08-23 23:37:14
- 실행: `bash QA/autorun/run.sh`
- 세션: x11
- 대기: 진입/이탈 후 각 15초 (external_app 폴링은 10초 주기)
- 문맥: 가짜 장치 `device:block:QA_AUTORUN:SN_AUTORUN:sdz9` (하드웨어 없이 `fake_context.py` 주입)

### 집계

| PASS | FAIL | SKIP | N/A |
|---|---|---|---|
| 42 | **6** | 0 | 4 |

> **FAIL 0 이면 통과다.**
> SKIP 은 판정할 수 없었던 칸(앞 단계가 실패해 잴 대상이 없음),
> N/A 는 물을 필요가 없는 칸(preopen 회차의 auto_run 등)이다.

### 결과

| # | 조합 | 거짓양성 | auto_run | auto_close | 부수피해 | 비고 |
|---|---|---|---|---|---|---|
| 1 | `clean/-/txt` | PASS | PASS | **PASS** | PASS |  |
| 2 | `clean/-/pdf` | PASS | PASS | **PASS** | PASS |  |
| 3 | `clean/cold/docx` | PASS | PASS | **FAIL** | PASS | wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03000003)을 닫았다 |
| 4 | `clean/cold/pptx` | PASS | PASS | **FAIL** | PASS | wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03200003)을 닫았다 |
| 5 | `preopen/-/txt` | PASS | N/A | **FAIL** | PASS | 창 추적 실패로 pkill 폴백을 탔다 |
| 6 | `preopen/-/pdf` | PASS | N/A | **PASS** | PASS |  |
| 7 | `preopen/cold/docx` | PASS | N/A | **PASS** | PASS |  |
| 8 | `preopen/cold/pptx` | PASS | N/A | **PASS** | PASS |  |
| 9 | `clean/linger/docx` | PASS | PASS | **FAIL** | PASS | wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03000003)을 닫았다 |
| 10 | `clean/warm/docx` | PASS | PASS | **FAIL** | PASS | 창 추적 실패로 pkill 폴백을 탔다 |
| 12 | `clean/-/txt(close=false)` | PASS | PASS | **PASS** | PASS |  |
| 13 | `clean/-/txt(재진입)` | PASS | PASS | **PASS** | PASS |  |
| 11 | `clean/-/txt(수정)` | PASS | PASS | **FAIL** | PASS | 저장 대화상자가 떠서 창이 남았다 |

### 결론

- 3번(cold)·10번(warm) 모두 통과 — LibreOffice 경로는 정상이다.
- 5번 `auto_close FAIL` 은 **이미 확인된 결함**이다(같은 파일 선점). 새 문제가 아니다.
- 11번 실패 = **저장 안 한 변경이 있으면 창이 안 닫힌다.** 다른 회차의 PASS 는
  "문서를 안 건드렸을 때" 라는 조건이 붙은 PASS 다.
- **3개 회차에서 문서 창이 아닌 창을 닫았다.**
  `0x…0003` 처럼 앱이 맨 처음 만드는 창(스플래시·시작 화면)을 문서 창으로
  착각한 것이다. 4초 시점엔 문서 창이 아직 없고 그것만 있어서
  `find_opened_window()` 가 후보 1개짜리로 잡는다.
  **대기 시간을 늘려도 안 고쳐진다** — 잘못된 후보를 잡는 문제다.
- **2개 회차가 `pkill -f <경로>` 폴백으로 내려갔다.**
  이 폴백은 앱이 콜드로 떠서 cmdline 에 경로가 남았을 때만 우연히 먹힌다.
  서비스형(gedit)이나 웜 상태에서는 아무것도 못 죽인다.

### 환경 메모

- 회차 9 — 창을 닫으면 soffice 도 종료된다. **사실상 cold 와 동일**
- 회차 11 — 수정된 창이 안 닫혔다. 화면에 대화상자가 남았을 수 있다

### 상세

#### 회차 3 — `clean/cold/docx`

- 원인: wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03000003)을 닫았다
- 정책: `r_auto3|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true`

```
[auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.docx
[auto_close] closed via window 0x03000003: /tmp/fuse_root/autorun_15614/probe_doc.docx
[auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.docx
```


#### 회차 4 — `clean/cold/pptx`

- 원인: wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03200003)을 닫았다
- 정책: `r_auto4|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true`

```
[auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_slides.pptx
[auto_close] closed via window 0x03200003: /tmp/fuse_root/autorun_15614/probe_slides.pptx
[auto_run reset] /tmp/fuse_root/autorun_15614/probe_slides.pptx
```


#### 회차 5 — `preopen/-/txt`

- 원인: 창 추적 실패로 pkill 폴백을 탔다
- 정책: `r_auto5|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true`

```
[auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
[auto_close] closed via process fallback: /tmp/fuse_root/autorun_15614/probe_memo.txt
[auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt
```


#### 회차 9 — `clean/linger/docx`

- 원인: wmctrl -ic 로 안 닫혔다 / 대상이 아닌 창(0x03000003)을 닫았다
- 정책: `r_auto9|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true`

```
[auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.docx
[auto_close] closed via window 0x03000003: /tmp/fuse_root/autorun_15614/probe_doc.docx
[auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.docx
```


#### 회차 10 — `clean/warm/docx`

- 원인: 창 추적 실패로 pkill 폴백을 탔다
- 정책: `r_auto10|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true`

```
[auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_doc.docx
[auto_close] closed via process fallback: /tmp/fuse_root/autorun_15614/probe_doc.docx
[auto_run reset] /tmp/fuse_root/autorun_15614/probe_doc.docx
```


#### 회차 11 — `clean/-/txt(수정)`

- 원인: 저장 대화상자가 떠서 창이 남았다
- 정책: `r_auto11|X|X|X|X|X|X|device:block:QA_AUTORUN:SN_AUTORUN:sdz9|auto_run|true`

```
[auto_run] context matched, opening: /tmp/fuse_root/autorun_15614/probe_memo.txt
[auto_close] closed via window 0x02e000f8: /tmp/fuse_root/autorun_15614/probe_memo.txt
[auto_run reset] /tmp/fuse_root/autorun_15614/probe_memo.txt
```


### 원본

- external_app 로그: `QA/.autorun/run/external_app.log`
- api_server 로그: `QA/.autorun/run/api_server.log`
- 창 스냅샷: `QA/.autorun/run/r*_[0123]_*.txt` (`wmctrl -lpx` 형식)
- 직전 리포트: `QA/.last_autorun.md.1`
