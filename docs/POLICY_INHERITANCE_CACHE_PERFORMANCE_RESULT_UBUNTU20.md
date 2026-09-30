# CAAFS 상속 정책 캐시 최종 성능 평가 — Ubuntu 20.04

## 1. 결론

**판정: 조건부 병합 권장**

`codex/cache-inherited-policy`의 평가 커밋 `042faa32344fcc561f7340830fb9ed9e8e01bb31`에서 정책 캐시를 켜면 동일 환경의 cache-off 대비 공식 중앙값이 깊이 1/5/10/20에서 각각 **14.1% / 43.5% / 47.0% / 56.4% 감소**했다. p95와 p99도 모든 깊이에서 악화되지 않았다. 반대 순서 독립 확인에서도 깊이 10/20 중앙값이 각각 **76.8% / 64.7% 감소**해 효과 방향이 재현됐다. 별도 진단에서 `node_hits=6422`, `route_hits=979`가 실제로 증가했다.

따라서 상속 깊이가 큰 실제 경로의 정책 판정 비용을 줄인다는 병합 목적은 충족한다. 다만 측정 머신에서 Firefox가 8 vCPU 중 약 4 CPU를 지속 사용했고 load average가 대체로 7~10이었다. 이 결과는 같은 시점·같은 장비의 cache-off/on 상대 비교와 방향 판단에는 사용할 수 있지만, 절대 지연시간을 제품 성능 수치로 외부에 인용하려면 정숙한 Ubuntu 20.04 환경에서 다시 측정해야 한다.

이 평가는 이미 통과한 정확성 검증 V0~V6와 별개인 최종 성능 평가다.

## 2. 평가 대상

- 원격 브랜치: `origin/codex/cache-inherited-policy`
- 평가 시작 전 `git fetch` 수행
- 평가 커밋: `042faa32344fcc561f7340830fb9ed9e8e01bb31`
- 요구된 정확성 검증 커밋: `042faa32344fcc561f7340830fb9ed9e8e01bb31`
- 포함 관계: 통과. 평가 시점 원격 tip과 요구 커밋이 동일했다.
- 격리 clone: `/var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo`
- integrated 브랜치 병합·변경: 없음
- 제품 코드 및 정책 판정 코드 변경: 없음

## 3. Ubuntu 및 하드웨어 환경

| 항목 | 값 |
| --- | --- |
| OS | Ubuntu 20.04.6 LTS (Focal Fossa) |
| kernel | `5.15.0-139-generic #149~20.04.1-Ubuntu` |
| 가상화 | VMware full virtualization |
| CPU | 12th Gen Intel Core i5-12600KF, VM에 8 vCPU 할당 |
| CPU governor | VM에서 cpufreq governor 파일이 노출되지 않아 확인 불가 |
| 메모리 | 3.8 GiB, 평가 전 available 약 1.1 GiB, swap 2.0 GiB 중 약 755 MiB 사용 |
| backing filesystem | `/dev/sda5`, ext4, `rw,relatime,errors=remount-ro` |
| FUSE/libfuse | fusermount3 및 libfuse3 3.9.0; libfuse2 2.9.9도 설치됨 |
| GCC | 9.4.0 |
| Python | 3.8.10 |
| glibc / pthread | glibc 2.31 / NPTL 2.31 |
| page cache | 강제 drop하지 않음 |

환경 원본은 `environment-before.txt`, `environment-pre-cache-off.txt`, `environment-between-modes.txt`, `environment-after.txt`에 보관했다.

### 충돌 및 시스템 부하

초기 검사에서 과거 테스트 경로의 `context_aggregator` PID 75207과 wrapper PID 75205가 4일 이상 실행 중이었다. 실행 파일과 그 프로세스가 매핑한 IPC는 이미 `(deleted)` 상태였고 CPU 사용률은 0.0%였다. 사용자 승인 후 두 PID에만 `SIGTERM`을 보냈다. 이름이 남은 `/dev/shm/caafs_context`와 `/dev/shm/sem.caafs_sema`는 열린 사용자가 없음을 확인하고 삭제하지 않은 채 백업 이름으로 보존했으며, 전체 평가 종료 후 원래 이름으로 복원했다. aggregator는 삭제된 실행 파일에서 기동됐으므로 재시작하지 않았다.

평가 중 별도의 CAAFS 성능 runner나 daemon은 없었다. 그러나 Firefox main/content 프로세스가 합계 약 395% CPU를 장시간 사용했다. 평가 전 load average는 7.35/6.47/5.98, 공식 모드 사이는 9.05/8.97/7.90, 평가 후는 8.60/9.55/8.74였다. 이 부하는 최초 결과를 삭제하지 않고 반대 순서 확인 실행을 추가한 이유다.

## 4. 실행기 변경

기존 `QA/performance/run_performance_eval.sh`는 daemon 시작 시 `CAAFS_POLICY_CACHE`, `CAAFS_POLICY_CACHE_PROFILE`, `CAAFS_POLICY_TRACE`, `CAAFS_READDIR_PROFILE`을 모두 제거했다. 따라서 셸 앞에 `CAAFS_POLICY_CACHE=0`을 붙이는 방법으로는 cache-off를 측정할 수 없었다.

QA 실행기에 다음 최소 범위의 제어를 추가했다.

- `--policy-cache on|off`: daemon에 `CAAFS_POLICY_CACHE=1|0`을 명시적으로 전달한다.
- `--warmup N`: 깊이별 예열을 별도 `warmup/inheritance_depth.csv`에 기록한다. 공식 raw와 통계에는 포함하지 않는다.
- `--only-inheritance-depth`: 깊이 1, 5, 10, 20 fixture와 측정만 실행한다.
- `--policy-cache-profile`: 별도 진단에서만 cache counter 계측을 켠다.
- `--profile-ptrace-wrapper PATH`: destroy hook 로그가 생성되지 않는 환경에서 별도 진단 daemon의 실제 정적 카운터를 gdb attach로 읽는다.
- daemon `/proc/<pid>/environ`의 cache/profile 값을 `execution.log`에 기록한다.
- Linux `comm` 15자 절단으로 `pgrep -x context_aggregator`가 프로세스를 놓치는 문제를 full command-line 검사로 보완했다.
- 공식 측정에서는 `CAAFS_POLICY_TRACE`, `CAAFS_READDIR_PROFILE`, `CAAFS_POLICY_CACHE_PROFILE`을 모두 unset했다.

`bash -n`, `--help`, `git diff --check`, cache-off/on 3회 smoke를 먼저 통과했다. smoke에서 각 모드·깊이별 공식 raw 3개와 warmup 2개가 정확히 분리됐고 실패는 없었다.

## 5. 측정 조건

- 측정 항목: `inheritance_depth_access`만 사용
- 깊이: 1, 5, 10, 20
- 순서: cache-off → 시스템 상태 확인 → cache-on
- 각 mode × depth 예열: 50회, 공식 통계 제외
- 각 mode × depth 공식 측정: 1,000회
- 공식 표본: 총 8,000개
- 같은 commit, binary, fixture 생성 코드, fake context, ext4 backing filesystem, FUSE mount 옵션 및 측정 코드 사용
- 시간 원본: Python `time.monotonic_ns()` 차이
- 단위: ms
- 분위수: 정렬 후 0 기반 인덱스 `(n - 1) × p`에서 선형 보간
- 표준편차: 모집단 표준편차(`statistics.pstdev`)

## 6. 공식 결과

| 깊이 | 모드 | n | 실패 | 중앙값 | p95 | p99 | 평균 | 최소 | 최대 | 표준편차 |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-off | 1000 | 0 | 9.232 | 26.700 | 33.645 | 12.792 | 3.702 | 37.437 | 7.550 |
| 1 | cache-on | 1000 | 0 | 7.928 | 26.145 | 30.637 | 10.997 | 2.296 | 37.221 | 7.890 |
| 5 | cache-off | 1000 | 0 | 28.720 | 43.173 | 49.207 | 27.541 | 9.068 | 57.141 | 9.933 |
| 5 | cache-on | 1000 | 0 | 16.232 | 34.672 | 40.859 | 17.215 | 3.455 | 125.508 | 10.682 |
| 10 | cache-off | 1000 | 0 | 43.064 | 64.594 | 76.143 | 41.997 | 13.637 | 97.622 | 14.018 |
| 10 | cache-on | 1000 | 0 | 22.816 | 44.803 | 51.679 | 23.029 | 4.889 | 64.542 | 12.604 |
| 20 | cache-off | 1000 | 0 | 88.399 | 121.047 | 136.525 | 88.178 | 44.445 | 307.573 | 23.622 |
| 20 | cache-on | 1000 | 0 | 38.530 | 66.181 | 79.033 | 37.065 | 7.960 | 100.194 | 18.131 |

### cache-off 대비 cache-on 변화

변화율은 `(cache-on - cache-off) / cache-off × 100`이다. 음수는 지연시간 감소다.

| 깊이 | 중앙값 변화율 | p95 변화율 | p99 변화율 | cache-off/cache-on 배수 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | -14.125% | -2.080% | -8.940% | 1.164x |
| 5 | -43.480% | -19.689% | -16.966% | 1.769x |
| 10 | -47.019% | -30.640% | -32.129% | 1.887x |
| 20 | -56.414% | -45.326% | -42.111% | 2.294x |

깊이 1에도 고정 오버헤드가 생기지 않았고, 깊이가 커질수록 중앙값 개선이 14.1%에서 56.4%로 커졌다. 깊이 10/20의 p95와 p99도 각각 약 31~45%, 32~42% 개선됐다.

## 7. 반대 순서 독립 확인

높은 외부 부하와 열·순서 편향 가능성 때문에 최초 결과를 유지한 채 cache-on → cache-off 순서로 각 조합 1,000회를 추가했다. 이 8,000개는 공식 표본과 합치지 않았다.

| 깊이 | 모드 | n | 실패 | 중앙값 | p95 | p99 | 평균 | 최소 | 최대 | 표준편차 |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-off | 1000 | 0 | 16.114 | 29.287 | 36.058 | 16.367 | 3.533 | 48.356 | 7.831 |
| 1 | cache-on | 1000 | 0 | 9.869 | 26.915 | 31.714 | 12.005 | 2.200 | 38.876 | 7.951 |
| 5 | cache-off | 1000 | 0 | 27.075 | 44.020 | 51.332 | 26.715 | 8.950 | 146.747 | 11.131 |
| 5 | cache-on | 1000 | 0 | 12.524 | 36.922 | 50.780 | 16.583 | 3.433 | 181.777 | 14.841 |
| 10 | cache-off | 1000 | 0 | 47.095 | 65.974 | 75.228 | 45.680 | 19.077 | 89.253 | 13.353 |
| 10 | cache-on | 1000 | 0 | 10.907 | 42.290 | 51.495 | 18.023 | 5.040 | 56.166 | 12.714 |
| 20 | cache-off | 1000 | 0 | 95.981 | 126.303 | 142.203 | 93.537 | 43.503 | 242.008 | 21.374 |
| 20 | cache-on | 1000 | 0 | 33.893 | 66.782 | 76.488 | 34.227 | 8.049 | 98.482 | 19.253 |

| 깊이 | 중앙값 변화율 | p95 변화율 | p99 변화율 | cache-off/cache-on 배수 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | -38.759% | -8.098% | -12.047% | 1.633x |
| 5 | -53.742% | -16.127% | -1.075% | 2.162x |
| 10 | -76.840% | -35.899% | -31.549% | 4.318x |
| 20 | -64.687% | -47.125% | -46.212% | 2.832x |

순서를 반대로 바꿔도 모든 중앙값·p95·p99가 개선됐다. 깊이 5 확인 p99 개선은 1.1%로 작지만 회귀는 아니며, 깊이 10/20은 큰 개선을 유지했다.

## 8. 기존 공식 100회 결과와의 보조 비교

| 깊이 | 기존 중앙값 | 기존 p95 | 기존 p99 |
| ---: | ---: | ---: | ---: |
| 1 | 8.268 ms | 12.347 ms | 25.105 ms |
| 5 | 13.729 ms | 18.944 ms | 29.698 ms |
| 10 | 21.704 ms | 28.571 ms | 31.573 ms |
| 20 | 42.737 ms | 49.368 ms | 54.921 ms |

기존 결과는 장비·OS·부하가 같다는 증거가 없으므로 보조 자료일 뿐이다. 특히 이번 1,000회 결과의 p95/p99가 더 크다는 사실을 표본 수 차이 또는 cache 변화 하나로 단정할 수 없다. 병합 판단은 이번 평가 안의 동일 환경 cache-off/on pair를 사용했다.

## 9. cache profile 진단

공식 시간 결과와 분리해 cache-on, profile-on 상태에서 깊이별 15회, 총 60회를 수행했다.

| 카운터 | 값 |
| --- | ---: |
| node_hits | 6422 |
| node_misses | 49 |
| route_hits | 979 |
| route_misses | 49 |
| invalidations | 0 |
| evictions | 0 |
| xattr_size | 49 |
| xattr_read | 36 |
| parsed_lines | 36 |
| memory_limit | 4194304 |
| node_limit | 512 |
| route_limit | 256 |

`node_hits`와 `route_hits`가 모두 misses보다 크게 증가해 동일 경로 반복 접근이 실제 cache hit 경로를 사용함을 확인했다. fixture 생성 후 정책 세대가 측정 중 변하지 않았으므로 invalidation 0은 정상이고, 작은 fixture가 한도를 넘지 않아 eviction 0도 정상이다.

daemon의 내장 요약은 FUSE destroy hook에서 출력되지만 runner 종료 시 이 환경에서는 hook까지 완료되지 않아 첫 세 번의 진단에 로그가 없었다. 그 결과들은 삭제하지 않고 partial로 보존했다. 최종 진단에서는 제품 코드 변경 없이 별도 wrapper가 진단 daemon에만 debugger attach를 허용했고, 60개 접근 직후 debug symbol의 실제 `policy_cache_counters`를 읽고 detach했다. wrapper source, compile 명령, gdb 출력은 결과 트리에 있다. 이 진단은 공식 시간 표본에 포함되지 않는다.

## 10. 데이터 검증, 오류 및 이상치

- 공식 cache-off: 각 깊이 `status=ok` 정확히 1,000개, 총 4,000개
- 공식 cache-on: 각 깊이 `status=ok` 정확히 1,000개, 총 4,000개
- 공식 warmup: 각 모드·깊이 정확히 50개, 공식 raw와 분리
- 공식 8,000개 모두 duration > 0
- 반대 순서 확인도 각 조합 1,000개, 총 8,000개, 실패 0
- EACCES, ENOENT, mount failure, daemon crash, timeout, generation 오류, 무효화 폭주: 공식·확인 로그에서 없음
- 분석기는 raw CSV를 다시 읽어 `summary.csv`, `comparison.csv`, `validation.json`, `summary.md`를 생성했으며 양쪽 pair 모두 PASS

공식 결과에서 100 ms 초과 표본은 cache-off 깊이 20에 337개, cache-on 깊이 5와 20에 각각 1개였다. `2 × p99` 초과는 cache-off 깊이 20에 2개, cache-on 깊이 5에 1개였다. 확인 실행에서는 cache-on 깊이 5에 100 ms 및 `2 × p99` 초과가 6개 있었다. 이는 장시간 높은 Firefox CPU 부하와 일치하는 꼬리 이상치다. 그럼에도 cache-on p95/p99는 모든 깊이와 두 실행 순서에서 cache-off보다 낮았다.

## 11. 한계

1. VMware VM의 8 vCPU 환경이며 CPU governor가 guest에 노출되지 않았다.
2. Firefox 고부하를 사용자 승인 없이 중단하지 않았기 때문에 절대 시간과 분산이 정숙한 머신보다 크다.
3. page cache를 강제로 비우지 않았으므로 실제 사용 환경과 같은 혼합 warm-cache 결과다.
4. 최초 pair와 확인 pair는 서로 다른 시각의 독립 실행이며 합쳐서 하나의 2,000표본 통계로 사용하지 않았다.
5. profile 카운터 추출은 destroy hook 문제 때문에 별도 attach 진단을 사용했다. 공식 시간은 이 도구 없이 측정했다.

## 12. 병합 권고 근거

- 깊이 10/20 중앙값: 공식 47.0%/56.4% 개선, 반대 순서 76.8%/64.7% 개선
- 깊이가 깊어질수록 공식 중앙값 cache 효과가 명확해짐
- 공식·확인 모두 모든 깊이의 p95/p99가 회귀하지 않음
- 깊이 1 고정 오버헤드 없음
- 공식·확인 총 16,000개에서 접근 실패 없음
- 실제 node/route cache hit 확인
- 높은 외부 부하에서도 효과 방향 재현

따라서 integrated 병합은 권장한다. 조건은 이 문서의 수치를 외부 절대 성능 보증으로 사용하지 않고, release 성능 수치가 필요하면 Firefox 등 경쟁 부하가 없는 Ubuntu 20.04에서 재측정하는 것이다.

## 13. 결과 위치

원격 결과 루트:

`/var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo/QA/performance/results/policy-cache-ubuntu20-20260914`

- 공식 cache-off: `cache-off/perf_cache_off_20260913_221719_790955`
- 공식 cache-on: `cache-on/perf_cache_on_20260913_222205_791736`
- 반대 순서 확인: `confirmation-reverse/`
- 유효 profile: `profile-attach/perf_cache_on_20260914_005501_798402`
- partial profile 시도: `profile/`, `profile-gdb/`
- 공식 통계: `analysis/`
- 확인 통계: `analysis-reverse/`
- 재개 기록: `progress.md`
- build/test/smoke 로그: `logs/`, `smoke/`
- 환경 캡처: `environment-*.txt`
- 재계산 및 진단 도구: `tools/`

## 14. 재현 절차

기존 `context_aggregator`, 성능 runner, CAAFS mount 및 사용 중인 IPC가 없는지 먼저 확인한다. 실제 사용 중인 IPC는 제거하지 않는다.

```bash
git clone --single-branch --branch codex/cache-inherited-policy \
  https://github.com/yusin0313-byte/2026_Kwangwoon_Univ_ohyes.git repo
cd repo
git fetch origin codex/cache-inherited-policy
git merge-base --is-ancestor 042faa32344fcc561f7340830fb9ed9e8e01bb31 HEAD
make clean
make -j2
make test

bash QA/performance/run_performance_eval.sh \
  --policy-cache off --warmup 50 --runs 1000 \
  --only-inheritance-depth --output QA/performance/results/<run>/cache-off

bash QA/performance/run_performance_eval.sh \
  --policy-cache on --warmup 50 --runs 1000 \
  --only-inheritance-depth --output QA/performance/results/<run>/cache-on
```

별도 profile counter attach 진단:

```bash
gcc -O2 -Wall -Wextra -o /var/tmp/profile_ptrace_wrapper \
  QA/performance/results/policy-cache-ubuntu20-20260914/tools/profile_ptrace_wrapper.c

bash QA/performance/run_performance_eval.sh \
  --policy-cache on --warmup 0 --runs 15 --only-inheritance-depth \
  --policy-cache-profile \
  --profile-ptrace-wrapper /var/tmp/profile_ptrace_wrapper \
  --output QA/performance/results/<run>/profile
```

통계는 `tools/analyze_policy_cache_results.py --help`의 인수를 사용해 명시적인 cache-off, cache-on, profile 디렉터리에서 재생성한다.

## 15. Git 처리

이 보고서를 작성하는 시점까지 외부 push와 integrated 병합은 수행하지 않았다. 결과 검증 후 `perf: record inherited policy cache benchmark` 메시지로 `codex/cache-inherited-policy`에 로컬 커밋만 만든다. push에는 별도 승인이 필요하다.
