# CAAFS 상속 정책 경로 캐시 구현 상세 보고서

> 이 문서는 코드 리뷰와 유지보수용 상세 자료다. 전체 동작을 처음 접하는 팀원은
> [상속 정책 캐시 팀 가이드](POLICY_INHERITANCE_CACHE_TEAM_GUIDE.md)를 먼저 읽는다.

작성일: 2026-09-11  
최종 갱신일: 2026-09-13
대상 브랜치: `codex/cache-inherited-policy`  
기능 구현 및 통합 커밋: `ddf7a0f3a0a26f43301bb6eb29045f3d0fbc98bf`  
작업 시작점: `codex/optimize-readdir`의 `1cfd641405f1cb3ad1df23d4cf6d543a5cf477fb`  
통합한 기준: `feat/integrated`의 `a09d54ab8cb139b50ddbf1ca7da02fa52156245e`

## 1. 범위와 결론

이번 구현은 깊은 경로를 반복해서 접근할 때 발생하던 부모 경로 문자열 처리,
조상별 `user.cafs.policy` xattr 조회, 동일 정책 문자열 재파싱을 줄인다. 성능을 위해
최종 허용·차단 결과를 무조건 재사용하지 않고, 다음 두 종류의 정적 정보만 장기
캐시한다.

1. 경로별 정책 xattr의 존재 여부와 정책 원문/파싱 결과
2. 대상 경로에서 정책 xattr이 있는 조상까지의 탐색 순서

시간, 요일, 공유 메모리 문맥, 정책 우선순위는 접근 시점마다 다시 평가한다. 따라서
가까운 조건부 정책이 현재 문맥과 일치하지 않을 때 더 높은 조상의 정책을 계속
탐색하는 기존 규칙이 유지된다.

제품에서 더 이상 사용하지 않는 기존 정책 설정 인터페이스는 구현·지원·검증 범위에
포함하지 않았다. 이 보고서에 나오는 수동 invalidation utility는 임의의 backing
xattr 변경 뒤 stale cache를 방지하기 위한 단일 목적의 운영 안전장치다.

## 2. 반드시 알아야 하는 수치

### 2.1 경로와 탐색 제한

| 항목 | 코드 값 | Ubuntu 22.04에서의 의미 | 초과/오류 처리 |
| --- | ---: | --- | --- |
| FUSE 경로 버퍼 | `PATH_MAX` | 일반적인 Linux/glibc 빌드에서 4,096바이트 | `strlen(path) >= PATH_MAX`이면 `POLICY_DENY`와 `DENY_ACCESS` 반환 |
| 실제 사용 가능한 경로 문자열 | 최대 4,095바이트 | 마지막 1바이트는 NUL 종료 문자 | 더 긴 경로는 캐시와 무관하게 fail-closed |
| 조상 탐색 반복 상한 | `POLICY_ROUTE_MAX_DEPTH = PATH_MAX` | 일반적으로 최대 4,096회 | 루트 `/`에 도달하지 못하면 부분 경로를 캐시하지 않고 deny |
| 경로 prefix 길이 저장형 | `uint16_t` | 표현 범위 0~65,535 | 실제 값은 `PATH_MAX` 미만으로 제한됨 |
| 상속 깊이 저장형 | `uint16_t` | 표현 범위 0~65,535 | 비정상적으로 루트에 도달하지 못한 오류 깊이는 `UINT16_MAX`(65,535) sentinel 사용 |
| 정책 action 내부 버퍼 | 64바이트 | `DENY_ACCESS`, `READ_ONLY_MODE` 등의 고정 문자열 저장 | `snprintf`로 잘라 쓰지만 현재 action 상수는 충분히 짧음 |
| generation 파일 경로 버퍼 | `PATH_MAX` | 기본값과 환경 변수 경로 저장 | 대상 배포에서는 4,095바이트 이하 경로를 사용해야 함 |

`PATH_MAX`는 “디렉터리 깊이 4,096단계 보장”과 정확히 같은 뜻은 아니다. 전체 경로
바이트 수가 먼저 4,095바이트 이하이어야 한다. 탐색 반복 수를 `PATH_MAX`로 둔 이유는
각 component가 한 글자인 최악의 경우에도 유효한 경로의 모든 조상을 방문할 수 있게
하기 위해서다.

경로 snapshot은 `uint16_t path_lengths[PATH_MAX]`와
`uint16_t depths[PATH_MAX]`를 사용한다. Ubuntu의 `PATH_MAX=4096` 기준 두 배열의 원소
저장 공간은 합계 16,384바이트이며, 함수 호출 중 stack에 존재한다. 아래 4 MiB 캐시
메모리 한도에는 이 stack 공간이 포함되지 않는다.

### 2.2 캐시 용량과 메모리 제한

| 항목 | 코드 값 | 적용 범위 |
| --- | ---: | --- |
| 정책 노드 캐시 slot | 512개 | 경로별 xattr 없음/빈 값 또는 정책 원문·파싱 데이터 |
| 상속 경로 캐시 slot | 256개 | 대상 경로별 정책 노드 prefix 길이와 상속 깊이 |
| 공유 동적 메모리 상한 | 4 MiB = 4,194,304바이트 | path 복사본, 정책 원문, 파싱 배열, route 길이/깊이 배열 |
| 한 노드에서 영구 캐시 가능한 xattr 원문 | 최대 256 KiB = 262,144바이트 | 초과하면 현재 접근은 평가하지만 영구 캐시하지 않음 |
| 한 노드에서 사전 파싱 가능한 비어 있지 않은 정책 줄 | 최대 64줄 | 초과하면 원문 기반 evaluator를 사용하고 영구 노드 캐시하지 않음 |
| 파싱된 정책 한 줄 저장 공간 | 4,096바이트 | NUL을 제외한 실제 정책 문자열은 최대 4,095바이트 |
| 한 정책 줄의 분리 필드 | 최대 12개 | 현재 전체 형식의 weekday와 `mode:`까지 보존 |
| generation token 관측 버퍼 | 128바이트 | 데몬이 최대 127바이트와 NUL을 보관 |
| `read()` 최종 판정 캐시 | FUSE worker thread당 1개 | 단일 경로 판정만 thread-local로 보관 |

4 MiB는 캐시가 동적으로 소유하는 데이터에 대한 상한이다. 컴파일 시 고정되는 512개
노드 entry 배열, 256개 route entry 배열, mutex/counter, 호출 stack의 route snapshot은
포함하지 않는다. 따라서 프로세스의 총 RSS 상한이 4 MiB라는 뜻은 아니다.

slot 제한과 메모리 제한은 동시에 적용된다.

- 노드가 512개를 넘으면 노드 table 안에서 가장 오래 사용하지 않은 entry를 교체한다.
- route가 256개를 넘으면 route table 안에서 가장 오래 사용하지 않은 entry를 교체한다.
- 두 table의 동적 데이터 합이 4 MiB를 넘으려 하면 양쪽 table에서 가장 오래된 entry를
  비교하여 공간이 확보될 때까지 퇴출한다.
- 새 entry 하나가 단독으로 4 MiB보다 크면 저장하지 않는다.
- lookup은 64비트 FNV-1a hash를 먼저 비교하지만 최종적으로 전체 경로 `strcmp`도
  수행하므로 hash collision만으로 다른 경로가 적중하지 않는다.
- hash table이 아니라 고정 배열을 선형 검색한다. 최악의 lookup 비교 범위는 node
  512개, route 256개다.
- TTL은 없다. 유효성은 LRU 시간이 아니라 `policy_generation` 일치 여부로 결정한다.

### 2.3 정책 직렬화와 시간 값

현재 전체 정책 줄은 최대 12필드를 지원한다.

```text
rule_id|start|end|wifi|bt|process|network|device|action|hide|weekdays|mode
```

| 필드/값 | 형식과 수치 |
| --- | --- |
| `start`, `end` | legacy 정수 시각 또는 정확히 5자리 `HH:MM`; 새 형식의 분은 `00` 또는 `30`만 허용하며 내부 비교는 하루 기준 분 0~1,439 |
| legacy 종료 시각 | 예: 종료 `18`은 18:59까지 포함 |
| weekday | ISO-8601 월요일=1, 일요일=7 |
| `mode` | `mode:match` 또는 `mode:mismatch` |
| `action` 우선순위 점수 | `show=5`, `deny+hide/hide=4`, `deny=3`, `read_only=2`, `auto_run=1`, `allow=0` |

4/6/7/8필드 legacy 형식과 9~12필드 형식을 계속 해석한다. 4,096바이트 이상인 한 줄,
12개보다 많은 필드 또는 파싱할 수 없는 줄이 하나라도 있으면 그 노드는 immutable
`ParsedPolicyLine[]` 대신 원문 evaluator를 사용한다. 원문 전체가 256 KiB 이하라면
원문 자체는 캐시할 수 있지만, 각 접근에서 줄을 다시 분리·평가하여 기존 결과를
보존한다. 잘못된 한 줄 때문에 같은 xattr의 다른 정상 줄까지 버리지는 않는다.

### 2.4 generation과 동시성 수치

| 항목 | 값/형식 |
| --- | --- |
| 프로세스 내부 `policy_generation` 초기값 | 1 |
| `context_generation` 초기값 | 0 |
| 기본 외부 generation 파일 | `/tmp/caafs-policy-generation` |
| 환경 변수 | `CAAFS_POLICY_GENERATION_FILE` |
| 게시 문자열 | ASCII `UPDATING:<token>\n`, `COMMITTED:<token>\n`, `ABORTED:<token>\n` |
| generation 파일 권한 | `0644` |
| lock 파일 생성 mode | `0644` 요청; 실제 최초 권한에는 process umask 적용 |
| writer token | `<time_ns>-<pid>-<thread_id>` |
| writer lock 파일 | `<generation-file>.lock` |
| 프로세스 간 잠금 | Linux `fcntl.flock(..., LOCK_EX)` advisory lock 1개 |

writer는 임시 파일에 generation 상태를 쓰고 `fsync`, `chmod(0644)`, `os.replace` 순서로
원자적으로 게시한다. 웹 API와 외부 앱 각각의 process-local `threading.Lock`에 더해
generation lock 파일의 `flock`으로 두 프로세스 사이의 갱신 구간도 직렬화한다.

데몬은 조상 하나마다 generation 파일을 읽지 않는다. 동시 변경 없이 한 번에 끝나는
일반 `resolve_policy()`는 탐색 시작과 결정 직전에 확인하므로 조상 깊이에 관계없이
내부 확인 횟수는 2회다. 같은 조건의 `read_policy_status()` 최종 판정 cache miss는
사전 확인 1회와 resolver 내부 2회를 합쳐 3회이며, thread-local hit는 사전 확인 1회만
발생한다. 확인 도중 generation/context가 바뀌면 안전한 snapshot을 얻을 때까지 재시도하므로
이 경우 횟수에는 고정 상한이 없다. `readdir()`은 항목 처리 경계와 부모 결과 재사용
경계에서 추가 확인하므로 항목 수에는 영향을 받지만 상속 깊이마다 확인하지는 않는다.

외부 파일 상태별 처리는 다음과 같다.

| 상태 | 동작 |
| --- | --- |
| generation 파일 없음(`ENOENT`) | 빈 token 상태로 동작; API/FUSE 경로가 이후 파일을 만들면 token 변화로 무효화 |
| `UPDATING` | 영구 캐시를 우회하고 xattr을 직접 조회 |
| `COMMITTED` | token 변화 감지 시 `policy_generation` 증가 후 새 generation으로 lazy rebuild |
| `ABORTED` | token 변화로 이전 generation을 무효화한 뒤 캐시 사용 가능 |
| open/read 오류(`ENOENT` 제외) | 해당 판정에서 영구 캐시를 우회 |
| writer가 `UPDATING` 상태에서 종료 | 수정 전 판정을 재사용하지 않고 계속 uncached 경로 사용 |

### 2.5 실행 옵션과 측정 수치

| 환경 변수/옵션 | 기본값 | 활성 조건 | 의미 |
| --- | --- | --- | --- |
| `CAAFS_POLICY_CACHE` | 활성 | 값이 정확히 `0`이면 비활성 | 정적 node/route cache와 read 최종 cache 사용 여부 |
| `CAAFS_POLICY_CACHE_PROFILE` | 비활성 | 값이 정확히 `1` | 종료 시 9개 cache counter 기록 |
| `CAAFS_POLICY_TRACE` | 비활성 | 값이 정확히 `1` | 민감할 수 있는 상세 정책 추적 |
| `CAAFS_READDIR_PROFILE` | 비활성 | 값이 정확히 `1` | readdir 호출 범위 계측 |
| 성능 runner 기본 반복 | 100회 | `--runs N`, N은 1 이상 정수 | 공식 측정은 100회 이상 |
| 성능 runner 빠른 모드 | 10회 | `--fast` | 환경 점검용이며 공식 결과가 아님 |
| 상속 깊이 측정점 | 1, 5, 10, 20 | 고정 | `inheritance_depth_access` series |
| 산출 통계 | mean, median, min, max, p95, p99 | 모든 측정 series | 시간 원본은 `time.monotonic_ns()` |

profile counter는 다음 9개다: node hit/miss, route hit/miss, invalidation, eviction,
xattr size lookup, xattr value read, 사전 파싱 줄 수. 공식 시간 측정에서는 세 profile/trace
환경 변수를 모두 끈다.

## 3. 캐시 key와 자료구조 형식

### 3.1 노드 캐시

key는 `마운트 기준 전체 경로 + policy_generation`이다. entry는 다음 형태다.

```text
policy_node_cache_entry
├─ occupied: bool
├─ hash: uint64_t
├─ generation: unsigned long
├─ lru: unsigned long
├─ path: char*
└─ data: cached_policy_data* 또는 NULL
```

`data == NULL`은 정책 xattr이 없거나 빈 값이라는 뜻이다. `cached_policy_data`는 refcount,
메모리 회계값, raw 크기, 규칙 수, 파싱 여부, 원문 포인터와 flexible array 형태의
`ParsedPolicyLine rules[]`를 가진다. cache entry가 교체되는 동안 evaluator가 데이터를
참조할 수 있으므로 refcount가 0일 때만 해제한다.

### 3.2 상속 경로 캐시

key는 `대상 전체 경로 + policy_generation`이다.

```text
policy_route_cache_entry
├─ occupied/hash/generation/lru
├─ path: 대상 전체 경로
├─ node_count
├─ path_lengths[]: 대상 문자열에서 정책 노드까지의 prefix 길이
└─ depths[]: 대상 자신=0, 부모=1, 조부모=2, ...
```

완성된 부모 경로 문자열을 노드마다 중복 저장하지 않고, 대상 경로의 prefix 길이만
`uint16_t`로 저장한다. route에는 정책 xattr이 존재하는 노드만 가까운 순서로 들어간다.
평가할 때 prefix를 복원하여 직접 정책부터 순서대로 검사한다.

### 3.3 최종 read 판정 캐시

전역 영구 결과 cache가 아니라 worker thread당 한 칸짜리 최적화다. 다음 값이 모두
동일할 때만 재사용한다.

```text
path
+ context_generation
+ policy_generation
+ current_hour
+ current_minute
+ ISO weekday
```

초 단위는 key가 아니다. 현재 정책 시간 조건의 해상도가 분 단위이기 때문이다.

### 3.4 API 응답 형식

직접 정책이 없는 항목은 다음 상속 metadata를 가진다.

| 필드 | JSON 형식 | 의미 |
| --- | --- | --- |
| `direct_policy_present` | boolean | 대상 자신의 xattr 존재 여부; 이 경우 `false` |
| `policy_state` | string | `inherited` 또는 `none` |
| `inherited_from` | string/null | 가장 가까운 정책 xattr 후보의 논리 경로 |
| `applied_policy_source` | string/null | 현재 문맥·시간에 실제 일치한 가장 가까운 조상 |
| `inheritance_depth` | integer/null | 직접 대상=0 기준이며 부모는 1 |
| `inherited_policies` | array | 표시용 조상 정책 목록 |
| `effective_action` | string/null | 현재 적용되는 action |
| `effective_hide` | boolean | 현재 적용 정책의 hide 여부 |
| `inherited_rule_id` | string/null | 현재 적용되는 rule id |

가까운 조상의 xattr이 현재 문맥과 불일치하면 그 위치에서 멈추지 않고 더 높은 조상을
검색한다. API 값은 관리 화면의 preview이고, 실제 접근 허용 여부는 항상 FUSE daemon이
독립적으로 판정한다.

## 4. 정상 처리와 제한 초과 처리

| 상황 | 캐시/판정 동작 | 보안 방향 |
| --- | --- | --- |
| xattr 없음 또는 빈 xattr | node cache에 `data=NULL` 저장 가능 | 조상 탐색 계속 |
| 정상 xattr, 64줄 이하, 256 KiB 이하 | 원문과 immutable parsed rules 저장 | 동적 조건은 매번 재평가 |
| 64줄 초과 | 현재 접근에서 원문 평가, 영구 node cache 제외 | 기존 evaluator 결과 유지 |
| xattr 원문 256 KiB 초과 | 현재 접근에서 평가, 영구 node cache 제외 | 메모리 한도 밖의 장기 보관 방지 |
| 한 줄 4,096바이트 이상 또는 12필드 초과 | 원문 evaluator로 fallback | 다른 정상 줄도 계속 평가 |
| malloc/xattr 조회의 예상하지 못한 오류 | `POLICY_DENY` | fail-closed |
| 경로 길이 `>= PATH_MAX` | `POLICY_DENY` | fail-closed |
| 루트까지의 route를 완성하지 못함 | 부분 route 미저장, `POLICY_DENY` | 상위 deny 누락 방지 |
| cache가 가득 참 | LRU eviction 또는 해당 entry 미저장 | uncached 평가 가능 |
| context generation 변경 | 정적 node/route는 유지, 최종 판정 재사용 금지 | 새 문맥으로 재평가 |
| policy generation 변경 | 이전 generation entry lookup 제외 | 새 xattr/경로로 lazy rebuild |

## 5. 무효화가 발생하는 경로

FUSE 내부에서 다음 작업이 성공하면 `policy_generation`을 1 증가시킨다.

- `mkdir`
- `rmdir`
- `create`
- `unlink`
- `rename`
- copy hint로 정책 xattr을 복원한 경우
- `copy_file_range` 과정에서 정책 xattr을 복사한 경우

웹 API의 정책 추가·수정·삭제와 외부 앱의 LibreOffice 저장 후 정책 복원은 공통 Python
generation 모듈을 사용한다. QA와 성능 runner도 각 실행 artifact 디렉터리에 별도
generation 파일을 만들고 daemon과 공유한다.

API/FUSE 밖에서 backing directory의 xattr이나 경로를 직접 바꾸면 커널이 daemon에
변경 사실을 전달하지 않는다. 이 경우 변경 직후 단일 목적 invalidation utility로
새 `COMMITTED` token을 게시하거나, 해당 운영 환경에서 `CAAFS_POLICY_CACHE=0`을
사용해야 한다.

## 6. 파일별 변경 내역

아래 목록은 `feat/integrated`의 `a09d54a`와 기능 통합 커밋 `ddf7a0f`를 비교한 결과다.
상태 `A`는 추가, `M`은 수정이다. 이 보고서 파일은 보고서 작성 단계에서 추가됐다.

### 6.1 런타임 구현

| 상태 | 파일 | 형식 | 변경 내용 |
| --- | --- | --- | --- |
| M | `src/fuse_passthrough.c` | C | bounded node/route cache, LRU·refcount·mutex, generation 동기화, parse-once 평가, PATH_MAX 전체 탐색/fail-closed, read thread-local key, readdir 호출 범위 캐시와 통합, 구조 변경 callback invalidation, profile counter 추가 |
| M | `src/policy_eval.c` | C | 정책 줄을 immutable 구조로 한 번 분리하는 `policy_parse_line`, parsed evaluator, 분·요일·`mode:mismatch`, legacy wrapper 일치 처리 추가 |
| M | `include/policy_eval.h` | C header | `ParsedPolicyLine` 공개 구조체, 4,096바이트/12필드 상수, parsed/minute/weekday evaluator 함수 선언 추가 |
| A | `src/policy_generation.py` | Python module | API와 외부 앱이 공유하는 atomic generation publisher, process-local lock 관리, Linux `flock` 추가; Python 표준 라이브러리만 사용 |
| M | `src/backend/api_server.py` | Python/Flask | 정책 set/remove를 generation transaction으로 감쌈, 실패 시 503/fail-safe 응답, 상속 preview가 모든 조상을 탐색하도록 수정, 적용 출처·깊이 JSON 추가 |
| M | `src/external_app.py` | Python | LibreOffice 저장 후 xattr 복원을 `restore_policy_xattr()`로 분리하고 generation begin/commit/abort와 writer lock 적용 |
| M | `src/frontend/src/App.jsx` | React JSX | “직접 정책 없음”과 “상속 정책” 구분, 적용 출처와 상속 깊이 표시, preview가 실제 FUSE 판정은 아니라는 안내 추가 |
| A | `policy-manager/invalidate_policy_cache.py` | Python utility | 임의의 backing 변경 후 generation 파일에 atomic `COMMITTED` token을 게시하는 운영 안전장치 |

### 6.2 테스트·QA·문서

| 상태 | 파일 | 형식 | 변경 내용 |
| --- | --- | --- | --- |
| A | `docs/POLICY_INHERITANCE_CACHE_TEAM_GUIDE.md` | Markdown | 처음 접하는 팀원을 위한 용어, 실제 경로 예시, 캐시 동작, 개발 주의사항 설명 |
| A | `docs/POLICY_INHERITANCE_CACHE_VALIDATION_GUIDE.md` | Markdown | Ubuntu 22.04 환경 점검, 자동·FUSE QA, cache on/off, profile, 실패 모드, 용량·동시성, 공식 100회 성능 검증 절차 |
| A | `docs/POLICY_INHERITANCE_CACHE.md` | Markdown | 캐시 key, 의미 보존, 제한, 무효화, 외부 변경 제약, profile, 성능 측정법, Ubuntu 22.04 검증 항목 문서화 |
| A | `docs/POLICY_INHERITANCE_CACHE_IMPLEMENTATION_REPORT.md` | Markdown | 수치, 자료구조, fallback, 파일 manifest를 통합한 현재 보고서 |
| A | `QA/performance/run_performance_eval.sh` | Bash + embedded Python | 공식 100회 성능 runner와 CSV/Markdown/SVG 생성, fixture xattr 변경 전후 generation 게시 추가 |
| A | `QA/performance/성능평가_개선우선순위.md` | Markdown | 작업 시작점인 readdir 최적화 성능 결과와 후속 개선 우선순위 정리 |
| M | `QA/tools/qa_lib.sh` | Bash library | QA 실행별 generation 파일 생성, daemon 환경 전달, `qa_set_policy()`의 UPDATING/COMMITTED/ABORTED 게시 추가 |
| M | `QA/테스트_매트릭스.md` | Markdown | readdir xattr·rename·문맥 generation 회귀 검증 근거 연결 |
| M | `tests/c/README.md` | Markdown | 확장된 FUSE 통합 테스트 범위와 실행 설명 갱신 |
| M | `tests/c/test_fuse_integration.c` | C test | 상속 우선순위, 조건 불일치 후 조상 계속 탐색, generation 변경, rename, xattr 변경, cache on/off 동등성, 1,100단계 루트 deny 등 회귀 테스트 추가 |
| M | `tests/c/test_fuse_policy.c` | C test | parsed/legacy evaluator 동등성, minute/weekday/mismatch, 12필드 보존 테스트 추가 |
| M | `tests/test_api_server.py` | Python unittest | 상속 출처·깊이, 가까운 불일치 조상 건너뛰기, 분 단위/legacy 시간, generation writer 호출 검증 추가 |
| M | `tests/test_external_app.py` | Python unittest | xattr 복원 성공 시 commit, 실패 시 abort 검증 추가 |
| A | `tests/test_policy_generation.py` | Python unittest | UPDATING→COMMITTED atomic 상태와 commit 게시 실패 시 lock 해제 검증 추가 |

### 6.3 작업 시작점에서 함께 보존된 성능 산출물

`QA/performance/results/readdir-optimization-20260906/` 아래 20개 파일은
`codex/optimize-readdir`에 이미 포함돼 있던 공식 100회 측정 산출물이다. 캐시 적용 후
새로 측정한 결과가 아니라 이번 작업의 출발점과 비교 기준이다.

각 `baseline/`, `optimized/` 디렉터리는 동일한 10개 파일 형식을 가진다.

| 개수/디렉터리 | 경로 패턴 | 형식 | 내용 |
| ---: | --- | --- | --- |
| 3 | `charts/directory_listing_p95.svg`, `inheritance_depth_p95.svg`, `policy_count_p95.svg` | SVG | p95 확장성 그래프 |
| 1 | `environment.txt` | plain text | OS, 커널, FUSE, compiler 등 재현 환경 |
| 3 | `raw/context_to_block.csv`, `filesystem_operations.csv`, `scalability.csv` | CSV | 개별 반복의 원본 monotonic timestamp/지연 |
| 1 | `report.md` | Markdown | 실행 결과 해설 |
| 1 | `summary.csv` | CSV | machine-readable mean/median/p95/p99 집계 |
| 1 | `summary.md` | Markdown | 사람이 읽는 요약 표 |

작업 시작점의 `optimized/summary.csv`에 저장된 상속 깊이 수치는 다음과 같다.

| 깊이 | N | 중앙값 | p95 | p99 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 100 | 8.268 ms | 12.347 ms | 25.105 ms |
| 5 | 100 | 13.729 ms | 18.944 ms | 29.698 ms |
| 10 | 100 | 21.704 ms | 28.571 ms | 31.573 ms |
| 20 | 100 | 42.737 ms | 49.368 ms | 54.921 ms |

이 표를 “상속 캐시 적용 후 결과”로 해석하면 안 된다. 캐시 적용 후 공식 수치는 Ubuntu
22.04 대상 장비에서 profile을 끄고 같은 runner를 100회 실행하여 별도 결과 디렉터리에
기록해야 한다.

## 7. 검증 상태

### 완료된 검증

- Python 전체 unittest 93개 통과
- frontend 테스트 11개 통과
- frontend production build 통과
- `tests/c/test_fuse_policy.c`와 `src/policy_eval.c`로 구성한 C 정책 evaluator 단위
  suite 통과
- 같은 evaluator 단위 suite를 MinGW에서 `-Wall -Wextra -Werror`로 컴파일 통과
- QA/performance Bash 문법 검사 통과
- merge conflict marker와 `git diff --check` 오류 없음

### Ubuntu 22.04에서 직접 실행하고 기록할 항목

1. `CHECK.sh`로 실제 backing filesystem의 `user.*` xattr 지원 확인
2. `make clean && make && make test`
3. 실제 FUSE mount에서 `make qa`
4. `tests/c/test_fuse_integration.c`의 1,100단계 루트 deny와
   cache-disabled/cold/hit 동등성 회귀 테스트 실행
5. `CAAFS_POLICY_CACHE=0`과 기본 실행의 `EACCES`, `ENOENT`, hide 결과 비교
6. `QA/performance/run_performance_eval.sh --runs 100 --output <새-결과-디렉터리>`
7. 깊이 1/5/10/20 각각의 median, p95, p99 비교표 작성
8. 별도 소수 반복에서 `CAAFS_POLICY_CACHE_PROFILE=1`을 켜 9개 counter 기록
9. API 외부에서 backing xattr을 바꾼 뒤 명시적 invalidation 또는 cache-off 동작 확인

공식 성능 결과와 profile 실행 결과는 서로 다른 디렉터리에 보관해야 한다. profile
counter 증가에 따른 측정 왜곡을 공식 시간 결과에 섞지 않는다.

## 8. Ubuntu 22.04 의존성 평가

이번 변경으로 새 apt, pip, npm dependency는 추가되지 않았다.

- C: 기존 `libfuse3-dev`/`fuse3`, GCC, pthread, C11 atomics 범위
- Python: Ubuntu 22.04 기본 Python 3.10의 `os`, `tempfile`, `threading`, `time`,
  `fcntl` 표준 라이브러리 범위
- frontend: 기존 React/Vite toolchain 범위
- generation 직렬화: Linux에서 제공하는 `flock`, POSIX rename/replace 의미 사용

따라서 라이브러리 선택 자체는 Ubuntu 22.04에 맞는다. 남은 위험은 라이브러리 버전이
아니라 실제 배포 filesystem의 xattr 지원과 FUSE mount 환경에서의 기능·성능 검증이다.
