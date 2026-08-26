# auto_run / auto_close 테스트

`auto_run` 으로 파일이 열리고 `auto_close` 로 닫히는지를 **조건을 바꿔가며** 확인한다.
USB·WiFi 동글 없이 돈다.

> **실측 결과와 다음 단계는 [`결과_및_다음단계.md`](결과_및_다음단계.md) 에 있다.**
> (2026-08-26 실측 — **전 15회차 FAIL 0.** auto_run·auto_close 둘 다 정상이고, 수정한
> `.docx`/`.pptx` 도 UNO 로 저장한 뒤 닫힌다. gedit 처럼 UNO 가 없는 앱만 저장 대화상자에
> 막힌다.)

계획 문서: `plans/PLAN_autorun_테스트_2026-08-22.md`

## 쓰는 법

```bash
bash QA/autorun/fixtures.sh          # 시험 문서 만들기 (한 번만. --media 로 png,zip,mp4,noext 도)
bash QA/autorun/run.sh --only 1      # 1번 회차만 — 처음엔 이것부터
bash QA/autorun/run.sh               # 전 회차 (15회, 35~45분)
```

결과는 `QA/.last_autorun.md` 에 나온다. 직전 것은 `.md.1` 로 밀린다.

| 파일 | 역할 |
|---|---|
| `fixtures.sh` | 진짜 docx/pptx/pdf/txt 시험 문서 생성. 이름·내용 전부 ASCII |
| `run.sh` | 15회차 실행 + 리포트 생성 |

## 왜 하드웨어가 필요 없나

```
  실제:  USB 꽂힘 → dev_detector → aggregator → 공유메모리 → api_server → external_app
  QA:                        fake_context.py → 공유메모리 → api_server → external_app
```

`external_app.py` 는 공유 메모리를 직접 안 읽고 `GET /api/context` 로 읽는다.
그래서 감지기를 전부 빼고 `fake_context.py` 하나로 대체된다.
**FUSE 데몬도 필요 없다** — external_app 은 백업 디렉터리(`/tmp/fuse_root`)를 직접 스캔한다.

필요한 것은 **api_server + external_app + X11 세션** 셋뿐이고, 앞의 둘은 `run.sh` 가 띄운다.

## 축과 회차

```
  ① 대상 파일이 이미 열려 있나     clean / preopen
  ② LibreOffice 상태               cold / linger / warm
  ③ 확장자                         txt / pdf / docx / pptx
```

축 ②는 **창이 뜨는 속도**를 바꾼다. `external_app.py` 가 새 창을 4초만 기다리기 때문에
(`find_opened_window(..., timeout=4)`) 그 속도가 결과를 가른다.

| 상태 | 뜻 | 창 뜨는 데 |
|---|---|---|
| `cold` | 프로세스 없음 | 10초+ |
| `linger` | 창은 없고 프로세스만 남음 (한 번 켰다 껐다) | ? |
| `warm` | 프로세스 + 다른 문서 창 | 1초 미만 |

| # | 조합 | 무엇을 보나 |
|---|---|---|
| 1 | clean / - / txt | 기본 경로 (대조군) |
| 2 | clean / - / pdf | PDF 뷰어도 되나 |
| 3 | clean / cold / docx | **LibreOffice 가 4초를 넘기나** |
| 4 | clean / cold / pptx | Impress 도 마찬가지인가 |
| 5~8 | preopen / 4확장자 | **확정 결함 재현** |
| 9 | clean / linger / docx | 잔류 상태에서는 |
| 10 | clean / warm / docx | 웜이면 되나 → **3번과 비교** |
| 11 | clean / - / txt, 수정 후 저장 안 함 | 저장 대화상자에 막히나 |
| 12 | clean / - / txt, `auto_close=false` | **안 닫히는 게 맞다** |
| 13 | clean / - / txt, 재진입 | 두 번째에도 열리나 |
| 14 | clean / cold / docx, 수정 후 저장 안 함 | **UNO 가 저장하고 닫나** (11번의 LibreOffice 판) |
| 15 | clean / cold / pptx, 수정 후 저장 안 함 | Impress 도 마찬가지인가 |

**3번 실패 + 10번 통과 = 원인은 4초 타임아웃.** 리포트가 이 결론을 자동으로 뽑는다.

## 회차마다 판정 4개

| 판정 | 대상 |
|---|---|
| 거짓양성 | 문맥이 없는 동안 열리지 않았나 |
| `auto_run` | 문맥 진입 후 **새로** 생긴 대상 파일 창 |
| `auto_close` | 이탈 시점에 **존재하던** 대상 파일 창 — 누가 열었는지 안 따진다 |
| 부수피해 | 진입 전부터 있던 무관한 창이 살아 있나 |

`auto_close` 의 대상이 "누가 열었든"인 이유: **2026-08-20 결정에 따라 사용자가 미리 연
창도 닫아야 한다.** 미리 열어두면 auto_close 를 무력화할 수 있는 구멍이 되기 때문이다.

집계는 `PASS / FAIL / SKIP / N/A`. **`FAIL 0` 이면 통과.**
`SKIP` 은 잴 대상이 없어 판정 못 한 칸, `N/A` 는 물을 필요가 없는 칸이다.

## 판정을 어떻게 하나 — 창 목록만 믿지 않는다

이전 도구는 창 목록 스냅샷 **차이**만으로 판정했다가, 실행 중에 우연히 뜬 Nautilus 창을
"auto_run 이 연 창"으로 세서 오판했다. 그래서 증거를 두 개 쓴다.

```
  증거 ①  external_app 로그의 [auto_run] / [auto_close] 줄
          = 프로그램이 무엇을 하려 했는가

  증거 ②  창 목록 중 제목이 대상 파일을 가리키는 것만
          = 실제로 어떻게 됐는가
```

둘을 대조해 **실패 원인 문구까지 리포트에 찍는다.**

| 관측 | 리포트에 찍히는 것 |
|---|---|
| `[auto_run]` 줄이 없다 | `정책 미인식 — [auto_run] 로그가 없다` |
| 로그는 있는데 창이 없다 | `앱이 안 떴다 — 연결 프로그램 또는 4초 타임아웃` |
| `closed via process fallback` | `창 추적 실패로 pkill 폴백을 탔다` — **지금은 뜰 수 없다.** `external_app.py:499` 가 폴백을 없앴다(2026-08-25) |
| 제목이 안 맞는 창이 그 사이 떴다 | 판정에서 빼고 목록만 남긴다 |

## 주의

- **`context_aggregator` 를 끄고 돌린다.** 둘 다 공유 메모리 writer 라 서로 덮어쓴다.
  사전 점검에서 막는다
- **X11 세션이어야 한다.** Wayland 면 시작하자마자 중단한다 — 다 돌리고 나서 알면 늦다
- **`soffice` 를 강제 종료하는 회차가 있다.** 단일 인스턴스라 골라 죽일 수 없어
  사용자가 열어둔 문서도 같이 죽는다. 시작 전에 한 번 물어본다(`--yes` 로 생략)
- **돌아가는 동안 다른 창을 열거나 닫지 마라.** 제목 필터로 상당 부분 걸러지지만
  완전하지는 않다
- 11·14·15 번은 `xdotool` 이 필요하다. 없으면 그 회차만 SKIP 하고 리포트에 이유를 남긴다.
  14·15 는 타이핑이 창에 안 들어갔을 수 있으므로 `[auto_save] saved:` 로그로 한 번 더
  확인한다 — `no changes` 면 **PASS 로 보여도 판정을 SKIP 으로 내린다**
- 픽스처 폴더 이름은 **점으로 시작하면 안 된다.** `external_app.py:68` 이 숨김
  디렉터리를 통째로 건너뛴다 (2026-08-20 에 실제로 겪었다)

## 옵션

```
  --only <번호>   회차 번호만 (예: --only 3,10)
  --ext <확장자>  해당 확장자 회차만
  --wait <초>     진입/이탈 후 관찰 대기 (기본 15)
  --api-port <N>  api_server 포트 (기본 5000)
  --yes           soffice 종료 확인 질문 생략
  --keep          픽스처·문맥을 남긴다
  --reset-lo      LibreOffice 프로필을 옆으로 치운다 (복구 대화상자 제거)
  -h, --help      도움말
```
