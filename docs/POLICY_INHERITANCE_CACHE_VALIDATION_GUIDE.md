# CAAFS 상속 정책 캐시 구현 검증 절차

이 문서는 `codex/cache-inherited-policy` 구현이 정책 의미를 바꾸지 않고, 변경된
정책·문맥·경로를 안전하게 반영하며, 실제 반복 비용을 줄이는지 Ubuntu 22.04에서
검증하고 결과를 남기는 절차다.

검증 대상 기능은 FUSE daemon, 웹 API의 정책 쓰기, 외부 앱의 정책 xattr 복원,
QA fixture의 generation 게시다. 더 이상 사용하지 않는 정책 설정 인터페이스는
검증 범위에 포함하지 않는다.

## 1. 최종 통과 기준

아래 조건을 모두 만족해야 구현 검증 완료로 판정한다.

1. `make test`의 C/Python 테스트가 모두 통과한다.
2. 캐시를 끈 QA와 켠 QA가 모두 `FAIL 0`이고 허용·차단·숨김 결과가 동일하다.
3. 캐시가 warm 상태여도 직접 정책 우선, 조건 불일치 시 조상 계속 탐색, 폴더 hide
   예외가 유지된다.
4. context generation 변경 후 이전 최종 판정을 재사용하지 않는다.
5. 정책 변경 완료 후 첫 접근부터 새 정책이 적용된다.
6. 성공한 rename 뒤 이전 경로는 존재하지 않고 새 경로의 상속 정책을 다시 적용한다.
7. create/mkdir 대상에 부모 제한 정책이 적용된다.
8. generation 게시가 불완전하거나 읽기 오류가 나면 stale 허용 대신 캐시를 우회하거나
   fail-closed 한다.
9. 캐시 hit가 발생하고 반복 접근에서 xattr 조회와 정책 파싱 증가량이 줄어든다.
10. Ubuntu 22.04에서 공식 100회 성능 결과와 환경 정보가 재현 가능한 형태로 남는다.

핵심 동등성 조건은 다음과 같다.

```text
cache off 결과 = cold cache 결과 = warm cache hit 결과
```

정책 또는 문맥을 바꾼 뒤에는 다음 조건이 성립해야 한다.

```text
변경 완료 뒤 첫 접근 결과 = 새로운 정책/문맥으로 계산한 결과
```

## 2. 검증 단계와 책임

| 단계 | 검증 대상 | 실행 수단 | 실패 시 의미 |
| --- | --- | --- | --- |
| V0 | OS, FUSE, xattr, 도구 | `CHECK.sh`와 환경 기록 | 결과를 신뢰할 수 없는 환경 |
| V1 | 빌드와 정적 경고 | `make clean && make` | 컴파일 또는 의존성 문제 |
| V2 | 함수·callback 회귀 | `make test` | 정책 evaluator/cache 로직 문제 |
| V3 | 실제 FUSE 기준 동작 | cache-off `make qa` | 캐시와 무관한 기준 동작 문제 |
| V4 | 실제 FUSE 캐시 동작 | cache-on `make qa` | 캐시 때문에 정책 의미가 달라질 가능성 |
| V5 | hit/miss와 비용 감소 | profile `make qa-e2e` | 캐시 미사용 또는 invalidation 과다 가능성 |
| V6 | 변경·동시성·경계값 | 통합/수동 stress | stale cache, race, 메모리 제한 문제 |
| V7 | 성능 | 공식 100회 runner | 최적화 효과 부족 또는 tail latency 악화 |
| V8 | 증적 검토 | 보고서·로그·raw CSV | 병합 판단 근거 부족 |

## 3. 사전 준비

### 3.1 대상 환경

- Ubuntu 22.04 Jammy
- 저장소가 있는 backing filesystem에서 `user.*` xattr 사용 가능
- `libfuse3-dev`/`fuse3`, GCC, pthread, Python 3.10 사용 가능
- `setfattr`, `getfattr`, `mountpoint` 사용 가능
- 실제 QA 동안 `context_aggregator`가 실행되고 있지 않음

새 Ubuntu 장비를 처음 준비하는 경우에만 팀의 시스템 변경 승인을 받은 뒤
`SETUP.sh`를 사용한다. 이미 구성된 장비에서는 패키지를 다시 설치하지 말고
`CHECK.sh`로 상태만 확인한다.

### 3.2 정확한 커밋과 깨끗한 작업 트리 확인

저장소 루트에서 실행한다.

```bash
git branch --show-current
git rev-parse HEAD
git status --short
```

기록할 값:

```text
branch: codex/cache-inherited-policy
expected feature/report lineage: ddf7a0f 이상
working tree: 검증과 무관한 변경 없음
```

검증 중인 정확한 HEAD는 결과 보고서에 전체 40자리 hash로 기록한다. 이후 커밋이
추가되면 이전 결과를 새 HEAD의 결과로 간주하지 않는다.

### 3.3 결과 보관 디렉터리 준비

QA의 `.last_report.md`와 일부 artifact는 다음 실행에서 바뀔 수 있으므로 실행별로
복사한다. 작업 트리를 더럽히지 않도록 먼저 `/tmp`에 검증 디렉터리를 만든다.

```bash
VALIDATION_ID="$(date +%Y%m%d-%H%M%S)"
VALIDATION_DIR="/tmp/caafs-policy-cache-validation-$VALIDATION_ID"
mkdir -p "$VALIDATION_DIR"
set -o pipefail
printf '%s\n' "$VALIDATION_DIR"
```

검증 완료 후 이 디렉터리를 팀의 영구 보관 위치로 복사하거나, 필요한 요약과 성능
결과를 검토 후 저장소의 승인된 결과 디렉터리에 추가한다.

## 4. V0: 환경과 xattr 확인

### 4.1 환경 정보 기록

```bash
{
  date --iso-8601=seconds
  git rev-parse HEAD
  uname -a
  lsb_release -a
  pkg-config --modversion fuse3
  gcc --version | head -n 1
  python3 --version
  findmnt -T "${CAAFS_ROOT_DIR:-/tmp/fuse_root}" -o TARGET,SOURCE,FSTYPE,OPTIONS
} | tee "$VALIDATION_DIR/environment.txt"
```

`CAAFS_ROOT_DIR`를 별도로 사용한다면 이후 QA와 성능 runner에도 동일한 backing root를
사용한다.

### 4.2 프로젝트 사전 점검

```bash
bash CHECK.sh | tee "$VALIDATION_DIR/check.log"
```

필수 확인 항목:

- `fuse3` 관련 pkg-config 확인 통과
- `/etc/fuse.conf`의 `user_allow_other` 확인 통과
- backing directory에서 `user.cafs.policy` 생성·제거 probe 통과
- `setfattr` 사용 가능
- 기존 mount/socket/process 충돌 없음

`CHECK.sh` 10절의 xattr 검사가 실패하면 캐시 검증을 계속하지 않는다. 특히
`/tmp/fuse_root`가 xattr을 지원하지 않는 tmpfs 위에 있으면 xattr을 지원하는 실제
filesystem으로 `CAAFS_ROOT_DIR`를 옮긴 뒤 V0부터 다시 시작한다.

### 4.3 문맥 주입 충돌 확인

```bash
pgrep -a -x context_aggregator || true
```

QA는 `fake_context.py`가 공유 메모리에 문맥을 주입한다. 실제 aggregator가 동시에
실행되면 테스트 문맥이 덮어써지므로 결과를 인정하지 않는다. 프로세스가 보이면
담당자와 확인한 뒤 QA 시간 동안만 중지한다.

## 5. V1: 깨끗한 빌드

```bash
set -o pipefail
make clean
make 2>&1 | tee "$VALIDATION_DIR/build.log"
```

통과 기준:

- exit code 0
- `context_aggregator`, `caafs_daemon` 생성
- 새 compile error 없음
- cache 관련 warning 없음
- Ubuntu의 `pkg-config --cflags --libs fuse3`로 정상 링크

`set -o pipefail`은 `tee`가 성공했더라도 앞의 `make`가 실패하면 전체 명령을 실패로
처리하기 위해 필요하다.

## 6. V2: 자동 단위·통합 테스트

### 6.1 전체 테스트

```bash
set -o pipefail
make test 2>&1 | tee "$VALIDATION_DIR/make-test.log"
```

`make test`는 다음을 실행한다.

- daemon 빌드
- `tests/c/test_fuse_policy`
- `tests/c/test_fuse_integration`
- `tests/c/test_policy_edge`
- `tests/c/test_detectors`
- `python3 -m unittest discover -s tests -p 'test_*.py' -v`

통과 기준:

- exit code 0
- 각 C 실행 파일의 `PASS:` 출력 확인
- Python 마지막 결과 `OK`
- assertion failure, segmentation fault, abort 없음

### 6.2 캐시 구현 핵심 C 테스트 확인

다음 테스트 이름이 실행 대상에 포함됐는지 로그와 소스를 함께 확인한다.

| 테스트 | 검증 내용 |
| --- | --- |
| `test_parent_deny_is_inherited` | 부모 deny 상속 |
| `test_show_overrides_inherited_deny` | 자식 직접 show 우선 |
| `test_direct_deny_hide_overrides_parent_show` | 직접 deny+hide 우선 |
| `test_conditional_child_miss_continues_to_parent` | 가까운 조건부 정책 불일치 후 조상 계속 탐색 |
| `test_read_cache_rejects_previous_context_generation` | 문맥 변경 후 read 판정 재사용 금지 |
| `test_policy_invalidation_changes_next_cached_decision` | 정책 변경 후 새 결과 적용 |
| `test_successful_rename_invalidates_inherited_route` | rename 후 새 상속 경로 계산 |
| `test_external_generation_invalidates_next_access` | 외부 generation token 변경 감지 |
| `test_cache_hit_and_disabled_results_are_identical` | cache-off/cold/hit 동등성 |
| `test_route_deeper_than_1024_reaches_root_policy` | 1,100단계에서 루트 deny 도달 |
| `test_readdir_rechecks_context_generation` | 다음 readdir에서 새 문맥 사용 |
| `test_readdir_refreshes_context_during_listing` | 열거 도중 문맥 변경 처리 |

이 테스트들은 [test_fuse_integration.c](../tests/c/test_fuse_integration.c)에 있다. 특히
1,100단계 테스트가 Ubuntu에서 실제로 실행되어야 PATH_MAX 변경 검증을 완료한 것으로
본다.

### 6.3 Python generation 테스트 확인

다음 테스트가 포함돼야 한다.

- `UPDATING:<token>` 게시 후 동일 token의 `COMMITTED:<token>` 게시
- commit 상태 게시 실패 시 Linux writer lock 해제
- 웹 API 정책 set/remove에서 generation begin/commit/abort 호출
- 외부 앱 xattr 복원 성공 시 commit, 실패 시 abort

관련 파일:

- `tests/test_policy_generation.py`
- `tests/test_api_server.py`
- `tests/test_external_app.py`

## 7. V3: 캐시 비활성 기준 QA

먼저 캐시가 없는 상태의 실제 FUSE 결과를 기준으로 확보한다.

이 절차는 QA 기본값인 `QA_USE_SUDO=0`을 전제로 한다. `QA_USE_SUDO=1`이면 `sudo`가
상위 shell의 `CAAFS_POLICY_CACHE`와 profile 변수를 제거할 수 있고 현재 launcher는 이
두 값을 명시적으로 다시 전달하지 않는다. sudo가 필요한 환경에서는 daemon 환경에
실제로 전달됐음을 먼저 확인하거나 QA launcher를 보완하기 전까지 cache on/off 결과를
인정하지 않는다.

```bash
set -o pipefail
CAAFS_POLICY_CACHE=0 make qa 2>&1 | tee "$VALIDATION_DIR/qa-cache-off-console.log"
cp QA/.last_report.md "$VALIDATION_DIR/qa-cache-off-report.md"
cp -a QA/.artifacts "$VALIDATION_DIR/qa-cache-off-artifacts"
```

`make qa`는 빌드, `make test`, 실제 FUSE e2e 01~07을 실행한다.

통과 기준:

- build PASS
- unit PASS
- e2e `FAIL 0`
- 현재 기준에서 `KNOWN-FAIL 0`
- daemon mount/unmount 오류 없음

`KNOWN-FAIL`이 생기면 단순히 exit code만 보고 통과시키지 않는다. 기존 승인 항목인지
확인하고, 새 항목이면 병합을 중지한다. `FIXED`가 나오면 해당 known-fail wrapper와
테스트 매트릭스 갱신 여부를 확인한다.

### 7.1 캐시가 실제로 꺼졌는지 확인

정확성 기준 QA와 별도로 대표 상속 시나리오 한 번에 profile을 함께 켠다.

```bash
CAAFS_POLICY_CACHE=0 CAAFS_POLICY_CACHE_PROFILE=1 \
  bash QA/e2e/04_folder_inherit.sh \
  2>&1 | tee "$VALIDATION_DIR/qa-cache-off-profile-check.log"
grep "POLICY_CACHE_PROFILE" QA/.artifacts/04_folder_inherit/fuse_log.txt \
  | tee "$VALIDATION_DIR/qa-cache-off-profile-line.txt"
```

통과 기준:

- `node_hits=0`
- `route_hits=0`
- 시나리오 `FAIL 0`

hit가 0이 아니면 cache-off 환경 변수가 daemon에 전달되지 않은 것이므로 V3 결과를
폐기하고 launcher 환경 전달부터 수정한다.

## 8. V4: 캐시 활성 QA

기본 설정으로 같은 QA를 다시 실행한다.

```bash
set -o pipefail
make qa 2>&1 | tee "$VALIDATION_DIR/qa-cache-on-console.log"
cp QA/.last_report.md "$VALIDATION_DIR/qa-cache-on-report.md"
cp -a QA/.artifacts "$VALIDATION_DIR/qa-cache-on-artifacts"
```

통과 기준:

- cache-off와 동일하게 `FAIL 0`
- cache-off에서 허용된 접근이 새로 차단되지 않음
- cache-off에서 차단/숨김된 접근이 새로 허용/노출되지 않음
- `EACCES`, `ENOENT`, hide, read_only 결과가 동일

### 8.1 캐시 관련 e2e별 확인 지점

| 시나리오 | 반드시 확인할 사례 |
| --- | --- |
| `01_time_deny` | 현재 분 안/밖, 자정을 넘는 시간 범위, 복수 시간 구간 |
| `02_wifi_deny_hide` | Wi-Fi 문맥 변경에 따라 hide+deny가 적용되고 해제됨 |
| `03_device_read_only` | 장치 문맥에서 읽기는 허용하고 write/unlink/rename은 차단 |
| `04_folder_inherit` | 부모 deny, 자식 read_only/show, 같은 노드 우선순위, 조건 불일치 후 부모 적용 |
| `05_folder_hide_rule` | 폴더 자신의 hide 예외와 자식 hide 상속 |
| `06_context_switch` | Wi-Fi/process/VPN 전환 뒤 같은 파일의 판정 변경 |
| `07_move_copy_policy` | rename 차단/허용, 이동 후 직접 정책 유지, 복사 정책 승계 |

실패하면 다음을 함께 보관한다.

```text
QA/.last_report.md
QA/.artifacts/<scenario>/failures.txt
QA/.artifacts/<scenario>/fuse_log.txt
QA/.artifacts/<scenario>/daemon.log
QA/.artifacts/<scenario>.out
```

## 9. V5: 캐시 hit와 계측 검증

공식 성능 측정과 섞지 않고 별도 진단 실행으로 수행한다.

```bash
set -o pipefail
CAAFS_POLICY_CACHE_PROFILE=1 make qa-e2e \
  2>&1 | tee "$VALIDATION_DIR/qa-cache-profile-console.log"
cp QA/.last_report.md "$VALIDATION_DIR/qa-cache-profile-report.md"
cp -a QA/.artifacts "$VALIDATION_DIR/qa-cache-profile-artifacts"
grep -R "POLICY_CACHE_PROFILE" QA/.artifacts \
  | tee "$VALIDATION_DIR/policy-cache-profile-lines.txt"
```

profile 한 줄에는 다음 9개 counter가 있어야 한다.

```text
node_hits
node_misses
route_hits
route_misses
invalidations
evictions
xattr_size
xattr_read
parsed_lines
```

통과 기준:

- 적어도 반복 접근이 있는 시나리오에서 node 또는 route hit가 0보다 큼
- cache-on QA 결과는 profile을 켜기 전 결과와 동일
- 정책 변경이나 rename이 있는 시나리오에서 invalidation 증가
- 동일 경로 반복 접근마다 xattr 조회와 parsed line이 같은 비율로 계속 증가하지 않음
- profile 때문에 `FAIL`이 새로 생기지 않음

hit 수치는 workload에 따라 달라지므로 고정된 최소 성능 목표로 사용하지 않는다.
중요한 것은 hit가 실제로 발생하고, 정확성 결과가 동일하며, xattr/parse 반복이 감소하는
방향인지 확인하는 것이다.

## 10. V6: 변경과 실패 모드 검증

### 10.1 정책 변경 직후

자동 검증은 `test_policy_invalidation_changes_next_cached_decision`과 e2e의 정책 재설정
사례가 담당한다. 수동 확인이 필요하면 다음 순서를 웹 정책 화면에서 수행한다.

```text
1. 부모 폴더에 show 정책 적용
2. 깊은 자식 파일을 여러 번 열어 캐시를 warm 상태로 만듦
3. 같은 부모 정책을 deny로 변경
4. 변경 성공 응답 뒤 자식 파일을 다시 열기
5. 첫 접근부터 EACCES인지 확인
6. deny 정책 삭제
7. 다음 접근에서 더 높은 조상 또는 기본 결과가 적용되는지 확인
```

통과 기준은 변경 성공 응답 이후 stale `show`가 한 번도 관측되지 않는 것이다.

### 10.2 문맥 변경 직후

```text
1. 특정 Wi-Fi에서 show, 다른 문맥에서 부모 deny가 되도록 정책 구성
2. show 문맥에서 같은 파일 반복 접근
3. QA 문맥 주입으로 다른 Wi-Fi 상태 적용
4. 같은 파일 read와 부모 readdir 재실행
5. 이전 show가 아닌 부모 deny/hide가 적용되는지 확인
6. 원래 문맥으로 돌아와 다시 허용되는지 확인
```

`06_context_switch` 결과와 C 통합 테스트가 이 동작을 자동으로 확인한다.

### 10.3 rename

```text
/source 부모: show
/destination 부모: deny 또는 read_only
/source/report.txt를 반복 접근하여 cache warm
```

검증 순서:

1. 제한된 destination으로 rename을 시도하고 `EACCES` 확인
2. destination 정책을 show로 바꾸고 rename 성공 확인
3. 이전 source 경로에서 `ENOENT` 확인
4. 새 destination 경로에서 파일 직접 정책과 새 부모 상속 정책 확인
5. 폴더를 rename한 경우 내부 자식도 새 조상 정책으로 재평가되는지 확인

실패한 rename은 generation을 증가시키지 않아야 하고 성공한 rename은 증가시켜야 한다.

### 10.4 create와 mkdir

```text
/restricted 부모에 read_only 또는 deny 적용
→ /restricted/new.txt 생성은 EACCES
→ /restricted/new-dir 생성은 EACCES
```

허용된 부모에서는 생성이 성공해야 한다. 생성 직후 새 항목에 직접 정책이 없어도 부모
정책을 상속하는지 확인한다.

### 10.5 generation 실패 모드

자동 테스트에서 다음을 확인한다.

- `UPDATING` 상태에서는 persistent cache 우회
- `COMMITTED` token 변경 후 policy generation 증가
- generation 파일 open/read 오류 시 해당 판정에서 cache 우회
- xattr 조회 또는 필수 allocation 오류 시 deny
- writer commit 게시 실패 시 lock 해제

운영 장애 주입은 별도 격리 환경에서만 수행한다. 공유 개발 장비의 실제 generation
파일을 임의로 깨뜨려 다른 사용자의 daemon 판정에 영향을 주면 안 된다.

## 11. V6 추가: 용량과 eviction 경계

현재 자동 테스트는 핵심 정책 의미와 1,100단계 route를 다루지만, 모든 용량 상한의
장시간 stress 결과까지 제공하지는 않는다. 병합 전 고위험 검증이 필요하면 다음
경계값을 별도 테스트로 추가하거나 격리된 mount에서 실행한다.

| 경계 | 직전 값 | 초과 값 | 기대 결과 |
| --- | ---: | ---: | --- |
| node slot | 512 | 513 | 오래된 node eviction, 결과 동일 |
| route slot | 256 | 257 | 오래된 route eviction, 결과 동일 |
| 정책 줄 수 | 64 | 65 | 65줄 노드는 원문 평가 fallback |
| 정책 xattr 원문 | 262,144바이트 | 262,145바이트 | 초과 원문은 persistent cache 제외 |
| 정책 한 줄 | 최대 4,095바이트 | 4,096바이트 | parsed cache fallback, crash 없음 |
| 정책 필드 | 12 | 13 | parsed cache fallback, legacy 결과 유지 |
| 논리 경로 | `PATH_MAX` 미만 | `PATH_MAX` 이상 | 초과 경로 deny/fail-closed |

각 경계에서 다음을 확인한다.

- RSS가 접근 횟수에 따라 계속 증가하지 않음
- eviction counter 증가
- use-after-free, double-free, segmentation fault 없음
- cache-off/cold/hit 결과 동일
- 제한 초과가 허용 범위 확대로 이어지지 않음

가능하면 AddressSanitizer 또는 Valgrind 실행 결과를 함께 보관한다. sanitizer build는
현재 Makefile의 공식 target이 아니므로 사용한 compiler flag와 명령을 결과 문서에
반드시 기록한다.

## 12. V6 추가: 동시성 stress

격리된 FUSE mount에서 여러 reader와 한 writer를 동시에 실행한다.

```text
reader 여러 개:
  같은 깊은 파일의 open/read/stat/readdir 반복

writer 한 개:
  부모 정책을 show ↔ deny로 반복 변경
  문맥 generation 변경
  허용되는 source/destination 사이 rename 반복
```

검증 기준:

- crash와 deadlock 없음
- commit 완료 이후 접근에서 이전 허용 결과가 남지 않음
- rename 성공 뒤 이전·새 경로가 동시에 유효한 것처럼 보이지 않음
- cache entry eviction 중 잘못된 경로의 정책이 반환되지 않음
- daemon 종료 시 refcount 관련 오류 없음

동시성 결과에는 reader/writer 개수, 반복 횟수, 실행 시간, CPU 수, 사용한 정책 전환
주기를 기록한다. 현재 저장소에는 이 stress를 공식 수행하는 전용 runner가 없으므로,
실행했다면 사용한 스크립트도 결과와 함께 보존해야 한다.

## 13. V7: 공식 성능 측정

정확성 QA가 모두 통과한 뒤 실행한다. profile과 trace는 공식 runner가 제거한 상태로
daemon을 시작한다.

```bash
set -o pipefail
QA/performance/run_performance_eval.sh \
  --runs 100 \
  --output "$VALIDATION_DIR/performance" \
  2>&1 | tee "$VALIDATION_DIR/performance-console.log"
```

runner가 마지막에 출력하는 실제 결과 디렉터리를 기록한다. 해당 디렉터리에 다음이
있어야 한다.

```text
environment.txt
README.md
report.md
summary.md
summary.csv
raw/context_to_block.csv
raw/filesystem_operations.csv
raw/scalability.csv
charts/directory_listing_p95.svg
charts/inheritance_depth_p95.svg
charts/policy_count_p95.svg
execution.log
fuse_daemon.log
```

### 13.1 상속 깊이 결과

`summary.csv`에서 다음 series를 확인한다.

```text
section: 정책 확장성
series: fuse_policy
metric: inheritance_depth_access
level: 1, 5, 10, 20
n: 100
```

다음 표를 작성한다.

| 깊이 | 기존 중앙값 | 새 중앙값 | 변화율 | 기존 p95 | 새 p95 | 기존 p99 | 새 p99 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 8.268 ms |  |  | 12.347 ms |  | 25.105 ms |  |
| 5 | 13.729 ms |  |  | 18.944 ms |  | 29.698 ms |  |
| 10 | 21.704 ms |  |  | 28.571 ms |  | 31.573 ms |  |
| 20 | 42.737 ms |  |  | 49.368 ms |  | 54.921 ms |  |

기존 값은 `readdir-optimization-20260906/optimized/summary.csv`의 작업 시작점이다.
새 결과와 OS, CPU governor, backing filesystem, FUSE 버전이 다르면 절대값 비교에
주의한다. 가장 신뢰도 높은 비교는 같은 Ubuntu 장비와 같은 설정에서 시작점 커밋과
현재 커밋을 각각 새로 100회 측정하는 것이다.

### 13.2 성능 판정

목표 수치를 사전에 고정하지 않는다. 다음을 함께 본다.

- 10단계와 20단계 median 감소 여부
- p95와 p99가 악화되지 않는지
- 1단계 경로에 과도한 고정 비용이 추가되지 않았는지
- `filesystem_operations`와 `directory_listing` 회귀 여부
- execution/fuse log에 재시도 또는 오류가 반복되지 않는지

한 번의 100개 표본만으로 통계적 유의성을 주장하지 않는다. 결과 변동이 크거나 max가
특이하게 크면 같은 환경에서 독립 실행을 반복하고 raw CSV를 함께 비교한다.

`CAAFS_POLICY_CACHE=0`을 성능 runner 앞에 설정해도 현재 runner가 daemon 환경에서 해당
변수를 제거하므로 cache-off 성능 실행이 되지 않는다. cache-on/off 공식 성능 비교가
필요하면 runner에 명시적인 cache mode 옵션을 먼저 추가하거나, 시작점 커밋을 별도
worktree에서 동일 조건으로 측정한다.

## 14. V8: 결과 증적과 최종 판정

### 14.1 반드시 보관할 파일

- 검증한 commit hash와 branch
- `environment.txt`
- `check.log`
- `build.log`
- `make-test.log`
- cache-off/on/profile QA console과 `.last_report.md`
- 실패가 있었다면 scenario별 `failures.txt`, `fuse_log.txt`, `daemon.log`
- profile counter 원문
- 공식 성능 결과 디렉터리 전체
- 수동·stress 검증에 사용한 절차와 스크립트

### 14.2 결과 보고서 템플릿

```markdown
# 상속 정책 캐시 검증 결과

- 실행 일시:
- 실행자:
- branch:
- commit:
- Ubuntu/kernel:
- FUSE/GCC/Python:
- backing filesystem:

## 자동 테스트

- CHECK.sh: PASS/FAIL
- clean build: PASS/FAIL
- make test: PASS/FAIL
- cache-off QA: PASS/FAIL, PASS __ / FAIL __ / KNOWN __
- cache-on QA: PASS/FAIL, PASS __ / FAIL __ / KNOWN __
- profile QA: PASS/FAIL

## 캐시 계측

- node hit/miss:
- route hit/miss:
- invalidation/eviction:
- xattr size/read:
- parsed lines:

## 상속 깊이 성능

| 깊이 | median | p95 | p99 |
| ---: | ---: | ---: | ---: |
| 1 | | | |
| 5 | | | |
| 10 | | | |
| 20 | | | |

## 추가 검증

- 정책 변경 직후:
- 문맥 변경 직후:
- rename/create/mkdir:
- 용량 경계:
- 동시성 stress:

## 미검증 항목

-

## 최종 판정

- merge 가능/불가:
- 근거:
```

### 14.3 병합 중지 조건

다음 중 하나라도 발생하면 성능이 좋아도 병합하지 않는다.

- cache-on에서만 허용·차단·hide 결과가 달라짐
- 정책 commit 이후 stale 허용이 한 번이라도 관측됨
- context generation 변경 후 이전 최종 판정 재사용
- rename 후 이전 조상의 정책이 새 경로에 남음
- route가 루트까지 완성되지 않았는데 접근 허용
- generation 파일 오류에서 stale cache 재사용
- crash, deadlock, use-after-free, 무제한 메모리 증가
- QA `FAIL` 또는 설명되지 않은 새 `KNOWN-FAIL`

## 15. 관련 문서

- 처음 보는 팀원: [상속 정책 캐시 팀 가이드](POLICY_INHERITANCE_CACHE_TEAM_GUIDE.md)
- 캐시 key와 무효화 설계: [상속 정책 경로 캐시](POLICY_INHERITANCE_CACHE.md)
- 상수·자료구조·파일별 변경:
  [상세 구현 보고서](POLICY_INHERITANCE_CACHE_IMPLEMENTATION_REPORT.md)
- QA 전체 구조: [QA README](../QA/README.md)
- e2e 시나리오: [QA e2e README](../QA/e2e/README.md)
- C 자동 테스트: [C 테스트 README](../tests/c/README.md)
