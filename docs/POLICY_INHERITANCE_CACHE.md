# 상속 정책 경로 캐시

## 보존하는 정책 의미

`resolve_policy()`는 대상 자신부터 루트까지 올라가며, 현재 시간·문맥에서
`POLICY_ALLOW`가 아닌 결과를 처음 반환한 노드를 선택한다. xattr이 존재해도 모든
줄의 조건이 불일치하면 그 노드는 `POLICY_ALLOW`이므로 다음 조상을 계속 확인한다.
`show`와 `auto_run`도 명시적인 결과이므로 부모 탐색을 중단한다. 같은 노드 안에서는
`show > deny+hide/hide > deny > read_only > auto_run` 순위를 유지한다.

폴더 자신의 `hide`/`deny+hide`는 폴더 자체를 숨기지 않고 자식에게 적용하는 기존
예외도 유지한다. 이 판단에 필요한 `matched_at_self`는 캐시에 저장한 정책 노드의
원래 상속 깊이로 계산한다.

## 캐시 내용과 key

최종 허용·차단 결과는 영구 캐시에 저장하지 않는다. 두 정적 캐시만 둔다.

- 노드 캐시 key: `마운트 기준 경로 + policy_generation`
  - xattr 없음/빈 값
  - xattr 원문
  - 줄과 `|` 필드를 한 번 분리한 `ParsedPolicyLine`
- 경로 캐시 key: `대상 경로 + policy_generation`
  - 정책 xattr이 존재하는 노드의 경로 prefix 길이와 상속 깊이(가까운 순)

현재 시간과 공유 메모리 문맥은 접근할 때마다 파싱된 줄에 다시 대입한다. 따라서
가까운 조건부 정책이 현재 문맥에 맞지 않으면 캐시에 다음 조상이 남아 있어 계속
탐색한다. `read()`의 스레드 지역 최종 결과 캐시에는 경로 외에
`context_generation + policy_generation + 현재 hour`가 모두 일치해야 한다.

## bounded 구조와 동시성

- 노드 최대 512개
- 대상 경로 최대 256개
- 두 캐시가 공유하는 동적 메모리 최대 4 MiB
- 노드당 캐시할 xattr 원문 최대 256 KiB, 사전 파싱 최대 64줄
- 한도를 넘는 정책은 기존 파서로 매번 안전하게 평가하며 영구 캐시에 넣지 않음
- 전역 mutex로 entry/refcount/LRU를 보호하고, 오래된 항목부터 퇴출
- `policy_generation`이 바뀌면 기존 항목은 즉시 lookup 대상에서 제외되고 나중에
  재사용 또는 퇴출되는 lazy invalidation 적용

## 무효화

FUSE 안에서 성공한 `create`, `mkdir`, `unlink`, `rmdir`, `rename`과 정책 복사
(`copy_hint`, `copy_file_range`)는 전역 `policy_generation`을 증가시킨다. 문맥 변화는
정적 캐시를 버리지 않지만 `context_generation` 불일치로 최종 read 결과를 재사용하지
못하게 한다. 시간 조건은 hour가 바뀌면 재평가한다.

웹 API는 backing directory의 xattr을 직접 쓰므로 FUSE 콜백으로 감지할 수 없다.
API와 데몬은 기본 `/tmp/caafs-policy-generation` 파일(환경 변수
`CAAFS_POLICY_GENERATION_FILE`)을 공유한다. 쓰기 순서는 다음과 같다.

1. API가 `UPDATING:<token>`을 atomic replace로 게시한다.
2. API가 xattr을 추가·수정·삭제한다.
3. API가 `COMMITTED:<token>`을 atomic replace로 게시한다.

데몬은 `UPDATING`을 보면 영구 캐시를 우회한다. API가 중간에 실패하거나 종료되어도
오래된 판정을 재사용하지 않고 느린 xattr 직접 조회 경로에 머무는 fail-safe 방식이다.

### backing directory 직접 변경 제한

`setfattr`, 다른 프로그램, backing directory 직접 rename처럼 API/FUSE 밖에서 한
변경은 커널이 이 데몬에 자동 통지하지 않으므로 자체 감지는 불가능하다. 직접 변경한
직후 반드시 아래 명령을 실행한다.

```bash
python3 policy-manager/invalidate_policy_cache.py
```

사용자 지정 generation 파일을 쓴다면 API, 데몬, 명령에 같은
`CAAFS_POLICY_GENERATION_FILE` 값을 지정해야 한다. 이 절차를 보장할 수 없는 환경은
`CAAFS_POLICY_CACHE=0`으로 영구 캐시를 끈다.

## 진단과 성능 측정

상세 로그는 기본으로 꺼져 있다. 별도 진단 실행에서만
`CAAFS_POLICY_CACHE_PROFILE=1`을 주면 종료 시 node/route hit·miss, invalidation,
eviction, 실제 xattr 크기/값 조회, 사전 파싱 줄 수를 한 줄로 기록한다.

공식 시간 측정에는 `CAAFS_POLICY_TRACE`, `CAAFS_READDIR_PROFILE`,
`CAAFS_POLICY_CACHE_PROFILE`을 모두 끄고 다음을 100회 실행한다.

```bash
QA/performance/run_performance_eval.sh --runs 100 --output <결과-디렉터리>
```

`raw/scalability.csv`의 `inheritance_depth_access` 1/5/10/20단계를 기준으로 중앙값,
p95, p99를 비교한다. 진단 카운터 실행은 공식 시간 결과와 별도 디렉터리에 둔다.

## 정책 표시 API

`GET /api/policies`의 직접 정책 없는 항목에는 다음 필드가 포함된다.

```text
direct_policy_present: false
applied_policy_source: /a
inheritance_depth: 3
```

가까운 정책이 현재 문맥에 불일치하면 더 높은 조상의 실제 적용 후보를 표시한다.
문맥 snapshot을 얻지 못하면 `applied_policy_source`는 `null`이고, 가장 가까운 조건부
후보는 `inherited_from`으로만 표시한다. 화면의 “직접 정책 없음”은 해당 항목 xattr이
없다는 뜻이지 실제 적용 정책이 없다는 뜻이 아니다.
