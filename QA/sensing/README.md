# QA/sensing — 문맥 감지 비용·감지 지연 측정

계획 정본은 `plans/PLAN_문맥감지비용_측정_2026-11-09.md`다. 이 폴더는 그중 **A·B-1·C** 를 한다(B-2 감지기 코드 계측은 없음).
결과는 `QA/.artifacts/sensing/` 에 쌓인다(`QA/.gitignore` 로 커밋 제외 — BSSID·MAC 이 남는다).

| 파일 | 측정 | 사람 손 | 시간 |
|---|---|---|---|
| `idle_cpu.sh` | A. 유휴 CPU·문맥 전환, 시스템 데몬 증가분(s1 − s0) | 스택 내리고 올리기만 | 10분 × 2~3 |
| `syscost.sh` | B-1. 감지기 주기당 CPU ms·문맥 전환·시스템 콜 | 없음 | 10분 × 2 |
| `detect_latency.py` | C. 실제 변화 → 판정이 바뀔 때까지 초 | USB·핫스팟·BT 조작 | 1~1.5시간 |
| `sensing_lib.py` | 위 둘(A·B-1)의 공용 — 대상 찾기·`/proc` 스냅샷·보고서 | — | — |

## 준비 (한 번)

```bash
sudo apt install sysstat strace linux-tools-$(uname -r) linux-tools-generic   # pidstat·strace·perf
chmod +x QA/sensing/*.sh QA/sensing/*.py                                     # 윈도우에서 옮기면 실행 권한이 빠진다
make clean && make && make -C detector
```

## 순서

```bash
# A — 기준선 → 유휴 (재는 동안 마우스·키보드를 건드리지 않는다)
./test.sh stop
bash QA/sensing/idle_cpu.sh s0            # 10분, 시스템 데몬만
./test.sh run                             # 창이 다 뜨고 1~2분 기다린 뒤
bash QA/sensing/idle_cpu.sh s1            # 10분
bash QA/sensing/idle_cpu.sh s2            # (선택) 앱 여러 개 띄우고 BT 기기 많은 곳에서
bash QA/sensing/idle_cpu.sh report

# B-1 — A 와 다른 시간에 (strace 가 대상을 느리게 한다)
bash QA/sensing/syscost.sh run            # perf 10분 + strace 10분
bash QA/sensing/syscost.sh report

# C — 스택이 떠 있는 상태에서
python3 QA/sensing/detect_latency.py show                     # 조건 후보 값 보기
python3 QA/sensing/detect_latency.py setup process
python3 QA/sensing/detect_latency.py run process              # 자동 30회 × 2방향
python3 QA/sensing/detect_latency.py setup usb 'device:…'     # show 출력 그대로
python3 QA/sensing/detect_latency.py run usb                  # Enter 누르고 바로 꽂기/뽑기, 5회 × 2
python3 QA/sensing/detect_latency.py setup wifi <핫스팟 BSSID>
python3 QA/sensing/detect_latency.py run wifi                 # 10회 × 2
python3 QA/sensing/detect_latency.py setup bt <기기 MAC>
python3 QA/sensing/detect_latency.py run bt                   # 5회 × 2 (사라짐은 1분 넘게 걸릴 수 있다)
python3 QA/sensing/detect_latency.py report
python3 QA/sensing/detect_latency.py clear                    # 끝나면 정리
```

짧게 먼저 돌려 보려면 `idle_cpu.sh s1 60`, `syscost.sh run 60`, `detect_latency.py run process --count 3`.

## 읽는 법

- **A**: CPU % 는 코어 1개 기준. "자식 %" 는 감지기가 `popen` 으로 띄운 `wpa_cli`·`ip` 몫이다(wait 한 자식만).
  데몬은 스레드별로 나온다 — 메인은 FUSE 요청 루프(유휴면 거의 0), 나머지가 0.2초마다 도는 `ctx_watch` 다.
  `s1 − s0` 은 감지기가 `wpa_supplicant`·`bluetoothd` 등에 시킨 일이다(다른 원인도 섞일 수 있다).
- **B-1**: 주기 수 = 측정 시간 ÷ 코드상 주기. perf 는 측정 중 새로 생긴 자식을 안 세고, strace 는 `-f` 라 센다.
- **C**: 정책은 "조건이 있으면 `deny`+`hide`" 한 줄이라 **나타남(→ 숨음)·사라짐(→ 보임) 둘 다** 잰다.
  사라짐 지연은 `mode:mismatch` 정책이 문맥을 벗어난 뒤에도 풀려 있는 시간과 같다.
  감지 순간 그 축이 신선도 임계를 넘었으면 무효(`valid=no`)로 빠진다. 사람 조작 축은 Enter 기준이라 반응 시간만큼 길게 나온다.

## 주의

- `context_aggregator` 와 `fake_context.py` 를 같이 띄우지 않는다(C 는 실제 감지기로 잰다)
- 수집기를 다시 띄웠으면 데몬도 다시 띄운다 — 아니면 90초 뒤 전부 `CONTEXT_TIMEOUT`
- C 의 측정 파일은 백킹 `/tmp/fuse_root/sensing_probe/` 에 만든다. `clear` 를 안 하면 정책이 남는다
