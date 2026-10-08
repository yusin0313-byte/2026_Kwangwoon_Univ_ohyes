# 상속 정책 경로 캐시 Ubuntu 20.04 정확성 검증 결과

## 판정

**Ubuntu 20.04 정확성 검증 통과**

이 결과는 `codex/cache-inherited-policy`의 구현 정확성에 한정한다. Ubuntu 22.04 공식
검증, V7 공식 성능 평가, 최종 성능 또는 병합 가능 판정은 포함하지 않는다.

검증 시작 대상은 `f213e3900a75d2523a1b875f9a953ce670e7316f`였다. 기존 작업 트리를
보호하기 위해 `/tmp/caafs-policy-cache-validation-LXe9mC2f/repo`의 clean clone에서
검증과 수정 작업을 수행했다.

## 환경

| 항목 | 확인 결과 |
|---|---|
| OS | Ubuntu 20.04.6 LTS |
| Kernel | 5.15.0-139-generic |
| FUSE | fuse3/libfuse3-dev 3.9.0, API version 31 compile/link 및 실제 mount/unmount PASS |
| Compiler | GCC 9.4.0, C11 atomics 및 pthread compile/link PASS |
| Python | Python 3.8.10, 표준 라이브러리 및 generation 테스트 PASS |
| glibc/pthread | NPTL 2.31 |
| Backing filesystem | `/dev/sda5`, ext4 |
| xattr | `user.cafs.policy` 생성/읽기/삭제 PASS |
| Python requirements | `requirements.txt`의 11개 고정 버전이 모두 정확히 설치됨 |

`python3 -m pip check`는 프로젝트 요구사항과 무관한 Ubuntu 시스템 패키지
`launchpadlib`의 `testresources` 누락을 보고했다. 프로젝트 고정 의존성은 모두 일치했고
94개 Python 테스트가 통과했다. FUSE 3.10 이후 전용 API 의존과 Python 3.9 이상 전용
문법/표준 라이브러리 의존은 발견되지 않았다.

## V0~V6 결과

| 단계 | 판정 | 핵심 결과 |
|---|---|---|
| V0 | PASS | 필수 패키지/명령, C11/pthread/FUSE31, ext4 xattr, 실제 FUSE mount/unmount 확인 |
| V1 | PASS | `make clean && make` exit 0, 두 바이너리 생성, 캐시/atomic/implicit declaration/pointer 경고 0 |
| V2 | PASS | C 테스트 4개 PASS, Python 94개 `OK`, assertion/crash/abort 0 |
| V3 | PASS | cache-off QA 69 PASS / 0 FAIL / 0 KNOWN-FAIL; profile hit 0 |
| V4 | PASS | cache-on QA 69 PASS / 0 FAIL / 0 KNOWN-FAIL; cache-off와 시각 외 report 동일 |
| V5 | PASS | profile QA 69 PASS / 0 FAIL / 0 KNOWN-FAIL; 9개 counter 확인 |
| V6 | PASS | 경계 테스트, generation 실패 회귀, ASan, 다중 reader/writer·eviction·RSS 스트레스 PASS |

V1의 유일한 빌드 경고는 기존 `context_aggregator.c`의 `_DEFAULT_SOURCE` 중복 정의다.
캐시 구현 관련 경고는 없었다.

## V0와 CHECK.sh

`/etc/fuse.conf`에는 사용자 승인 후 `user_allow_other`를 정확히 한 줄 추가했고
`18:user_allow_other`로 확인했다. `CHECK.sh`의 `bluetoothctl list`는 5초 timeout으로
한 번만 실행하고 결과를 재사용하도록 최소 수정했다. 시간 초과 시에도 스크립트가 계속되어
10절 xattr 검사까지 완료됐다.

`CHECK.sh` 전체 exit code는 실제 Bluetooth/Wi-Fi 장치, Nautilus/GUI/DISPLAY 같은 비필수
항목 때문에 1이었지만, 이번 fake-context 캐시 QA의 필수 V0 항목은 모두 통과했다. 호스트의
기존 `context_aggregator`(PID 75207)와 소켓은 종료하지 않고 PID/mount namespace, private
`/dev/shm`, 격리 소켓을 사용했다.

## 정확성 동등성과 profile

cache-off와 cache-on의 최종 QA report 차이는 실행 시각뿐이었다. C 통합 테스트에서도
cache-off, cold cache, warm hit의 status/action/matched-at-self 동등성을 확인했다.
부모 deny 상속, 자식 show/read_only/deny+hide 우선, 조건 불일치 후 조상 탐색, 폴더 hide
예외, context switch, rename, create/mkdir 제한의 결과가 동일했다.

cache-off의 `04_folder_inherit` 대표 profile:

```text
node_hits=0 node_misses=224 route_hits=0 route_misses=54 invalidations=0 evictions=0 xattr_size=224 xattr_read=111 parsed_lines=123
```

cache-on의 같은 시나리오 대표 profile:

```text
node_hits=67 node_misses=13 route_hits=42 route_misses=12 invalidations=2 evictions=10 xattr_size=13 xattr_read=6 parsed_lines=7
```

`node_hits`, `node_misses`, `route_hits`, `route_misses`, `invalidations`, `evictions`,
`xattr_size`, `xattr_read`, `parsed_lines` 9개가 모두 존재한다. 반복 접근 hit는 0보다 크고,
정책/context/rename 시 invalidation이 증가했으며 warm cache에서 xattr/parse 작업이 감소했다.
일반 profile 비활성 QA artifact에는 상세 `POLICY_CACHE` 로그가 없었다. 이는 성능 판정이
아니라 반복 작업 감소 방향만 확인한 것이다.

## V6 경계·동시성·실패 경로

통합 테스트에서 node cache 512/513, route cache 256/257, 정책 줄 64/65, cache blob
262,144/262,145바이트, 직렬화 한 줄 4,095/4,096바이트, 필드 12/13, 논리 경로
`PATH_MAX` 미만/이상, backing root를 포함한 실제 경로 경계, 상속 깊이 1,100단계를
검증했다. ext4가 큰 실제 xattr을 `ENOSPC`로 거부하므로 262,145바이트 경계는 cache
builder 단위 테스트로 검증했다.

최종 다중 스레드 FUSE 스트레스 결과:

```text
reader_count=4, reader_iterations=40, writer_cycles=20, eviction_files=520
wrong_content=0, stale_allow=0, stale_deny=0, reader_fail=0
rename_old_exists=0, rename_new_content=move-data
RSS 2260 KiB -> 6300 KiB (증가 4040 KiB)
evictions=78520, invalidations=83
```

제한된 스트레스 구간에서 crash, deadlock, use-after-free, double-free 또는 RSS 무제한 증가
징후는 없었다. GCC 9 ASan(`detect_leaks=1`, `halt_on_error=1`)으로 C 테스트 4개도 통과했다.

UPDATING/COMMITTED/ABORTED 게시와 writer lock 해제는 Python 테스트와 코드리뷰로 확인했다.
generation 파일을 판정 경계에서 읽지 못하는 회귀 테스트는 stale cache 대신 uncached
재판정을 확인한다. allocation 및 일반 xattr I/O 오류는 fault injector가 없어 코드 경로의
DENY/fail-closed 처리를 검토했다.

## 코드리뷰 발견 사항

- P0: 발견 없음.
- P1(수정 완료): backing root와 논리 경로 결합이 `PATH_MAX`를 넘을 때 `snprintf`가
  조용히 잘려 다른 경로를 참조할 수 있었다. 모든 FUSE 경로 조합을 검사하고
  `-ENAMETOOLONG` 또는 정책 DENY로 실패하도록 변경하고 경계 테스트를 추가했다.
- P1(수정 완료): generation 파일의 판정 직후 재확인이 실패하면 첫 경계에서 사용한 cache
  결과를 반환할 수 있었다. cached traversal을 버리고 uncached로 재판정하도록 resolve,
  node evaluation, readdir에 방어 로직과 회귀 테스트를 추가했다.
- P2(수정 완료): GCC 9의 test `snprintf` truncation 경고, 사용되지 않는 cache wrapper 경고,
  현재 weekday 필드 의미와 어긋난 테스트, 유효하지 않은 분 단위 QA fixture를 최소 수정했다.
- P2(수정 완료): `CHECK.sh` Bluetooth 검사 무한 대기를 timeout으로 제한했다.

mutex/refcount는 cache lock 안에서 참조를 획득하고 eviction 시 cache 소유 참조만 해제한다.
최종 동적 판정은 context generation, policy generation, 시간/요일 키를 확인하며 generation
읽기 실패 시 persistent cache를 사용하지 않는다. 성공한 rename/create/mkdir/unlink/rmdir만
in-process generation을 올리고, 실패 경로는 기존 route를 변경하지 않는다. readdir의 부모
결과 cache는 호출 범위를 넘지 않으며 context/policy generation 변화 시 폐기된다.

기존 `test_policy_edge`가 표시하는 6개 KNOWN-FAIL(비정규 빈 필드/5필드 형식, 한쪽만 열린
시간 범위, 과도하게 긴 정책 줄)과 2개 SKIP은 cache branch에서 새로 생긴 회귀가 아니며
공개 웹 API가 생성하는 정규 정책 형식 밖의 기존 baseline 항목이다. 자동 테스트 exit는
PASS이고, 최종 e2e QA의 KNOWN-FAIL은 0이다.

## 수정 파일

- `CHECK.sh`: Bluetooth 5초 timeout 및 단일 호출.
- `QA/e2e/01_time_deny.sh`: API가 허용하는 정확한 `HH:00`/`HH:30` fixture 사용.
- `src/fuse_passthrough.c`: GCC 9 경고 제거, backing 경로 길이 검사, generation 재확인 실패 시
  uncached 재판정.
- `tests/c/test_fuse_integration.c`: GCC 9 안전 경로 조합, cache 한계/깊이/PATH_MAX/generation
  실패 경계 및 동등성 회귀 테스트.
- `tests/c/test_policy_edge.c`: 11번째 weekday 필드의 현재 의미에 맞춘 검증.

## 미검증 또는 제한 사항

- Valgrind와 Clang sanitizer는 설치되어 있지 않아 실행하지 않았다. 패키지는 추가하지 않았다.
- `localtime()` 강제 실패와 실제 ext4 262,145바이트 xattr은 환경 제약으로 직접 재현하지 못했다.
- allocation 강제 실패는 fault injector가 없어 코드리뷰로만 확인했다.
- RSS 평가는 520개 eviction/동시성 구간의 bounded 관찰이며 장기 soak 증명은 아니다.
- GUI, 실제 Bluetooth/Wi-Fi, Nautilus 및 더 이상 사용하지 않는 CLI 기능은 범위 밖이다.

## 로그와 작업 트리 보호

원본 로그와 artifact는 다음 경로에 보존했다.

```text
/tmp/caafs-policy-cache-validation-20.04-20260913-093328
```

원본 작업 트리 `/home/isum450/test/2026_Kwangwoon_Univ_ohyes`는
`codex/analyze-tail-latency` / `a0d95be4db4cdefcbd052e9fe05878d984787bff` 상태와 기존
`src/frontend/dist/index.html` 수정, 미추적 C 바이너리를 그대로 유지했다. reset, clean,
stash, rebase, merge 또는 기존 프로세스 종료를 수행하지 않았다.

V7 `QA/performance/run_performance_eval.sh`, 공식 100회/1,000회 측정은 실행하지 않았다.
최종 성능 평가는 별도 작업으로 남는다.
