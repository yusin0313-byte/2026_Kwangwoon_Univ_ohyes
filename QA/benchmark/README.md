# CAAFS 벤치마크 (`QA/benchmark/`)

CAAFS 의 **평소 비용**(파일 작업이 얼마나 느려지나)과 **반응 시간**(문맥이 바뀐 뒤 언제 막히나)을 잰다.
계획·근거: `plans/PLAN_성능측정_2026-10-19.md`, 문헌 조사: `plans/RESEARCH_성능측정_사전조사_2026-10-19.md`.

(2026-10-19 우분투 확인 — 빌드 통과, `micro.sh --quick` 3분에 완료·정리 정상. 그때 난 `POLICY_COPY 2줄` 은
대용량 읽기·쓰기를 한 프로세스에서 한 탓이라 나눠 고쳤다. 같은 날 정식 `run_all.sh` 도 세 측정 모두 완료(micro 24분·macro 7.5분·pipeline 2분,
측정 유효성 정상·정리 정상, 결과 `run_all_20261019_174424`). 남은 것은 스택을 띄워 하는 반응 시간 실측·유휴 CPU)

## 실행 순서

```bash
make clean && make                     # 데몬·aggregator (헤더 의존성이 없으니 clean 필수)
make -C QA/benchmark                   # C 측정기 4개(순수 FUSE 데몬 포함) → QA/benchmark/bin/
./test.sh stop                         # 스택이 떠 있으면 내린다(아래 1~3 은 격리 실행)

bash QA/benchmark/run_all.sh --quick   # 1~3 점검(약 6~8분)
bash QA/benchmark/run_all.sh           # 1~3 정식(약 40~50분) → QA/.artifacts/benchmark/run_all_<시각>/INDEX.md
```

`run_all.sh` 는 아래 셋을 차례로 돌리고 각 "한눈에 보기" 를 `INDEX.md` 하나로 모은다. 하나가 실패해도 다음으로 넘어가고,
Ctrl+C 는 지금 측정을 정리한 뒤 나머지를 건너뛴다. 따로 돌리려면:

| 스크립트 | 정식 예상 시간 | `--quick` |
|---|---|---|
| `micro.sh` | 약 25~30분 | 약 3분(실측) |
| `macro.sh` | 약 10~15분(파일 1,000개 × 3라운드) | 1~2분 |
| `pipeline.sh` | 약 2~3분(1,000쌍) | 수십 초 |

예상 시간은 2026-10-19 `--quick` 실측(FUSE 요청당 수 ms)으로 계산한 값이다.

**순수 FUSE 기준선은 따로 돌린다**(`run_all.sh` 에 없다). `nopol − plain`(FUSE+데몬 기본 몫)을
"순수 FUSE 몫(`pure − plain`)" 과 "CAAFS 데몬 기본 몫(`nopol − pure`)" 으로 나누고, 같은 실행에서 "정책 판정 몫(`pol − nopol`)" 까지 잰다.
같은 `nopol` 이 실행마다 2배까지 달라(10-19 3.83ms / 10-27 1.82ms) 층별 몫은 한 실행 안의 값끼리만 뺀다
(2026-11-09 변경·우분투 확인 — `pure_fuse` 를 CAAFS 와 같은 `/tmp/fuse_root` 에 마운트해 경로 깊이를 맞췄다(전에는 CAAFS 쪽이 `.bench_<RUN_ID>` 한 단 깊어
`nopol − pure` 에 LOOKUP 1번, open 약 290µs 가 섞였다). 10-27 v3 보고서 4.7절의 데몬·FUSE 비중은 쓰지 않는다.
지금 결과는 파일 작업 FUSE 77~84% · 데몬 7~15% · 정책 8~11%, 정리 `Doc/claude/CAAFS_성능측정_재측정_2026-11-09_170022.pdf`).

요청당 시스템 콜 수는 `bash QA/benchmark/syscount.sh [--runs N] [--perf]` 로 센다(2026-11-09 추가·우분투 확인 — sudo(strace), 약 3분.
`summary.md` 에 작업 1번당 pure/nopol/pol 콜 수. `read`/`writev` 가 세 조건 같아야 비교가 맞다. 시간은 strace 영향으로 쓰지 않는다).

```bash
bash QA/benchmark/purefuse.sh --quick  # 점검(약 1~2분, 수치 인용 금지)
bash QA/benchmark/purefuse.sh          # 정식(약 13분, 4조건 × 4라운드, 조건당 1,000회) → purefuse_<시각>_<pid>/summary.md
```

```bash

./test.sh run                          # 4~5 는 실제 스택·감지기가 필요하다
python3 QA/benchmark/reaction.py process-auto 20               # 4. 반응 시간(자동)
python3 QA/benchmark/reaction.py setup wifi <BSSID>            #    반응 시간(사람)
python3 QA/benchmark/reaction.py trial wifi-off                #    상태를 바꾸는 순간 Enter
python3 QA/benchmark/reaction.py report
python3 QA/benchmark/reaction.py cleanup
python3 QA/benchmark/cpu_sampler.py stack --seconds 600 --csv /tmp/idle.csv   # 5. 유휴 CPU
python3 QA/benchmark/analyze.py --cpu /tmp/idle.csv
```

## 결과 보기

- 실행이 끝나면 터미널에 **`=== 한눈에 보기 ===`** 가 찍힌다. 파일을 안 열어도 핵심 숫자가 보인다.
- 상세는 `QA/.artifacts/benchmark/<종류>_<시각>_<pid>/summary.md`. 맨 위부터
  **한눈에 보기 → 오염 점검 → 읽는 순서·파일 안내 → 상세 표** 순이다.
  - 한눈에 보기 첫 줄 **측정 유효성**이 `정상` 이어야 아래 숫자를 쓴다.
  - 작업별 "FUSE 몫"(`nopol − plain`)과 "정책 판정 몫"(`pol − nopol`)을 µs·%·95% CI 로 보여 준다.
    비율은 C 측정값이 있으면 그것을 쓴다.
- 같은 폴더에 `summary.csv`(표 수치), `raw/`(호출 하나가 한 줄), `environment-before/after.txt`(부하 포함 환경),
  `fuse_daemon.log`(5MB 넘으면 `.gz`), `sanity.txt`, `execution.log` 가 있다.
- 반응 시간은 `python3 QA/benchmark/reaction.py report` 가 표로 보여 준다(원자료 `QA/.artifacts/benchmark/reaction/reaction.csv`).
- `analyze.py <결과 폴더>` 로 언제든 다시 계산할 수 있다(시드 고정 — 같은 값).
- `QA/.artifacts/` 와 `QA/benchmark/bin/` 은 git 에 안 올라간다.

## 뒷정리

- micro·macro·pipeline 은 끝나거나 **Ctrl+C 로 끊어도** 정리 함수가 돈다. 데몬 정지 → 언마운트(바쁘면 지연 언마운트) →
  백킹 작업 폴더(`/tmp/fuse_root/.bench_*`)·임시 마운트(`/tmp/caafs_bench_mount_*`)·임시 작업 폴더 삭제 →
  공유 메모리 삭제 → pipeline 은 자기가 띄운 aggregator 만 종료. **결과 폴더만 남는다.**
- 마지막 줄에 `정리 확인: 남은 것 없음` 이 찍혀야 정상이다. 남은 게 있으면 `[경고] 정리 후 남은 것: …` 이 찍힌다.
- `kill -9`·전원 차단처럼 정리 함수가 못 돈 경우:
  ```bash
  bash QA/benchmark/cleanup_leftovers.sh          # 목록만(아무것도 안 지운다)
  bash QA/benchmark/cleanup_leftovers.sh --fix    # 벤치마크 접두사가 붙은 것만 지운다
  ```
  공유 메모리는 실제 스택 것일 수 있어 알려만 준다.
- `reaction.py` 는 실제 스택 위에서 돌므로 끝나면 **`reaction.py cleanup`** 으로 대상 폴더와 가짜 프로세스 파일을 지운다.
  `process-auto` 는 Ctrl+C 로 끊어도 띄운 가짜 프로세스를 죽인다.

## 파일

| 파일 | 계획 항목 | 하는 일 |
|---|---|---|
| `micro.sh` | M1·M2·M3·M4·M8 | 시스템 콜 지연(파이썬+C), 정책 확장성(깊이·줄 수·조건 종류), 판정 함수 단독, 데몬 CPU |
| `macro.sh` | M5·M8 | `tar xf`·`ls -lR`·전체 읽기·`cp -r`·`rm -rf`·(있으면) `soffice` 변환, 작업별 데몬 CPU |
| `pipeline.sh` + `pipeline_probe.c` | M6 | 실제 aggregator 에 가짜 WiFi 이벤트 → 공유 메모리 반영 → 판정 뒤집힘(차단·해제) |
| `reaction.py` | M7 | 실제 문맥 변화(사람)·프로세스(자동) → 판정 뒤집힘. 코드상 예상 범위와 나란히 보고 |
| `cpu_sampler.py` | M8 | `/proc` 에서 CPU·문맥 전환. `stack` 은 유휴 상태 컴포넌트별 |
| `bench_ops.py` | — | 파이썬 측정 작업자(호출 하나씩 `monotonic_ns`) |
| `syscall_bench.c` | M2 | C 교차 측정기 — 비율(%)은 이 값으로 보고 |
| `policy_eval_bench.c` | M4 | `policy_parse_line`(캐시 miss)·`policy_eval_parsed_line_at`(캐시 hit) ns/회. `--print-cases` 로 조건 종류별 정책 줄을 내보내 `micro.sh` 가 같은 줄로 픽스처를 만든다 |
| `bench_context.py` | — | 현실적 크기의 문맥(WiFi 16·BT 20·프로세스 150·장치 3) 기록 + 2초마다 갱신시각 갱신 |
| `bench_lib.sh` | — | 공통: 격리 점검·결과 폴더·환경 기록·데몬 기동·정책 세대 토큰·정리·남은 것 보고·오염 점검 |
| `cleanup_leftovers.sh` | — | 중단된 실행의 잔여물 찾기(`--fix` 로 삭제) |
| `run_all.sh` | — | micro → macro → pipeline 연속 실행 + `INDEX.md` 로 요약 모음 |
| `pure_fuse.c` + `purefuse.sh` + `analyze_pure.py` | — | 순수 FUSE 기준선. 정책·로그·문맥 없이 시스템 콜만 넘기는 passthrough 데몬(콜백 집합·타임아웃 0·단일 스레드는 CAAFS 와 같게)을 같은 백킹에 마운트해 ext4 / 순수 FUSE / CAAFS 정책 없음 / CAAFS 불일치 정책(`fx_pol`, micro.sh 의 `pol` 과 같은 정책)을 비교. 분석은 `analyze.py` 의 통계 함수를 그대로 쓴다 |
| `syscount.sh` | — | 요청당 시스템 콜 수(pure/nopol/pol, `strace -c`, 선택 `--perf`). 층별 몫이 어디서 나오는지·두 데몬의 FUSE 요청 수가 같은지 확인 |
| `analyze.py` | — | bootstrap 95% CI, 오버헤드 분해, 회귀 기울기, 라운드 흔들림 → `summary.md`/`summary.csv` |

`QA/performance/run_performance_eval.sh` 는 예전 실행기다. 데몬 기동·정리·세대 토큰 부분을 `bench_lib.sh` 로 옮겨 왔다.

## 측정 조건 (micro·macro)

| 조건 | 경로 | 의미 |
|---|---|---|
| `plain` | 백킹 ext4 직접 | 기준 |
| `nopol` | 마운트, 정책 없음 | `nopol − plain` = FUSE 왕복 + 데몬 기본 처리(정책이 없어도 매 요청 조상 정책 캐시 조회·정책 세대 토큰 `stat`. 성공 로그 줄은 2026-11-09 부터 기본으로 안 쓴다). 둘의 몫은 `purefuse.sh` 의 `pure`(순수 FUSE) 조건으로 나눈다 |
| `pol` | 마운트, 모든 파일·폴더에 **불일치** 정책 | `pol − nopol` = 정책 판정 몫(통과 경로) |
| `ro` | 마운트, **일치** `read_only` (읽기 작업만) | 조건이 맞을 때의 판정 몫 |

## 해석 시 알아 둘 것

- **`summary.md` 맨 위 오염 점검이 0줄이어야 한다.** `CONTEXT_TIMEOUT` 이 있으면 문맥 갱신이 끊겨 통과 대신
  차단을 잰 것이고, `POLICY_COPY` 가 있으면 생성 측정에 정책 복사가 섞인 것이다.
- **표의 `실패` 열은 0 이어야 한다.** 실패한 호출은 통계에서 빠진다.
- 데몬은 기본 `-f -s` 로 띄운다. `test.sh` 는 `-d`(요청마다 디버그 출력)까지 켜서 띄우므로, 배포와 같은
  조건은 `--daemon-debug` 로 따로 잰다.
- 데몬은 `entry_timeout=0`·`attr_timeout=0`·`keep_cache` 없음이다. 그래서 매 `stat` 이 데몬까지 가고,
  매 `open` 때 그 파일의 페이지 캐시가 무효화돼 `read` 도 데몬까지 간다. 같은 fd 를 다시 읽는 경우만 데몬을 안 거친다(E27).
- 깊이 확장성의 `nopol` 기울기는 FUSE LOOKUP 이 깊이만큼 늘어나는 몫이다. **정책 몫은 `pol − nopol` 기울기**다.
- 라운드마다 조건 순서를 돌린다. 라운드 수가 조건 수의 배수여야 순서가 고르게 돈다 — micro 기본 4(조건 4개),
  macro 기본 3(조건 3개). `--quick` 은 2라운드라 고르지 않다(점검용).
- VM 에서 잰 값은 그 VM 기준이다. cold 캐시는 재지 않는다(호스트 캐시를 못 비운다).
- 반응 시간 실측(`reaction.py`)은 `deny`+`hide` 정책과 `stat()` 으로 본다. `open()` 으로 보면 차단될 때마다
  `external_app` 팝업이 뜨는데 데몬에 빈도 제한이 없어 쏟아진다.
- 방 조건(`room:`)의 반응 시간은 재지 않는다. 판정 비용만 `micro.sh` 의 조건 종류에 들어 있다.
