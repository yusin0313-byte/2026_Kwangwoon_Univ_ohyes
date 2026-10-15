# FUSE 정책 로직 검증 — 다중 정책 충돌 및 논리 구조

| 항목 | 값 |
|---|---|
| 작성일 | 2026-08-09 |
| 대상 브랜치 | `test/expand-test-coverage` |
| 검증 범위 | `src/policy_eval.c`, `src/fuse_passthrough.c` (FUSE 집행 경로 전체) |
| 검증 방법 | 정적 코드 분석 **only** — 실행·테스트하지 않음 |
| 제외 | Python 백엔드/프론트엔드(표시 전용), CLI 설정기 |

---

# 결론

**정책 우선순위의 뼈대는 올바르게 설계·구현되어 있다.** 같은 노드 안에서는 위험도 순위로,
노드 간에는 가까운 노드 우선으로 고르는 2단 구조가 `docs/PolicyPriorityDesign.md`의 설계대로
동작한다. 폴더 정책 상속과 폴더 자신의 `hide` 예외 처리도 의도대로 들어가 있다.

**처음 12건을 찾았고 이후 F-13~F-17 이 붙었다. 2026-09-23 현재 17건 중 9건이 해결됐고,
4건은 범위 밖(🔒)으로 닫았으며, 4건이 남았다**
(F-14~F-17 은 2026-09-20 에 들어온 문맥 갱신시간 초과 차단과 그 실측에서 나온 것이다).

| 심각도 | 남음 | 요지 |
|---|---|---|
| 🔴 치명 | 0 | F-1·F-2 해결 |
| 🟠 높음 | 3 | 자식이 부모 차단 해제(F-5, **설계상 의도**) / 웹 UI 미리보기가 hide 를 안 봄(F-13, 표시만 틀림) / 미리보기·`auto_run` 이 신선도를 안 봄(F-15) |
| 🟡 중간 | 0 | — |
| ⚪ 낮음 | 1 | `deny` 폴더의 `opendir` 통과(F-11 잔여) |
| 🔒 범위 밖 | 4 | legacy `hide`가 `read_only`를 삼킴(F-4) — 웹 UI·API·CLI 어느 입구로도 안 생겨 2026-09-23 닫음 / 빈 필드 파싱 붕괴(F-10) / `start|X` 시간 범위 영구 비매칭(F-12) — 둘 다 손 `setfattr` 전용이라 2026-09-14 닫음 / 페이지 캐시가 `read` 판정을 우회(F-17) — `direct_io` 안 켜기로 2026-09-23 닫음 |
| ✅ 해결 | 9 | F-1·F-2·F-3·F-6·F-7·F-8·F-9 / `read` 캐시가 stale 을 봄(F-14, 2026-09-20) / stale 차단을 팝업에서 구분(F-16, 2026-09-22) |

(2026-09-23 갱신 — F-14·F-16 은 해결됐는데 🟠·⚪ 에 남아 있었고, F-17 은 표에 없었다.
F-10·F-12 는 2026-09-14 에 🔒 로 닫혔는데 이 표에만 남아 있었다. 이제 이 표가 현재 상태다)

> **2026-08-25 소스 확인 — F-1·F-2·F-3·F-7·F-8·F-9 가 `feat/integrated` 에서 해결됐다**
> (2026-08-24 팀원 코드 이식분). **어서션이 없으므로 회귀 감시를 붙이는 것이 다음 할 일이다**
> (`E13`·`E14`·`E15`·`E21`~`E23`). F-6·F-11 은 그 전인 2026-08-14 에 해결·부분 해결됐다.

~~**가장 먼저 고칠 것**: `policy_eval.c` 의 필드 파싱(F-10·F-12·D11). 셋 다 같은 함수의
같은 분기에서 나오며, 조용히 다른 정책으로 격하된다는 점이 공통이다.~~
**2026-09-14 — 셋 다 범위 밖(🔒)으로 닫혔다.** 정책 입력 경로를 웹 UI 하나로 상정하기로 했고,
`format_policy_string()`(`api_server.py:977`)은 이런 문자열을 만들지 않는다(최소 10필드,
빈 값은 `X`, 짝 없는 시간은 400). 셋 다 손 `setfattr` 전용이다. 감시(`test_policy_edge.c`
KNOWN-FAIL)만 유지한다. ~~**지금 가장 먼저 고칠 것은 F-4·F-13 이다**~~ (2026-09-23 — F-4 가 🔒 로 닫혀 **F-13·F-15 를 묶은 미리보기 수정이 먼저다**. 아래 「권장 수정 순서」).

**핵심 진단(2026-09-20 갱신)**: 실패 시 동작이 fail-open 이던 것은 집행부(`fuse_passthrough.c`)에서
fail-close 로 뒤집혔다 — xattr 을 못 읽으면 `POLICY_DENY` 다. **파서(`policy_eval.c`)는 갈렸다** —
문맥이 낡으면 fail-close 지만(`policy_context_timeout()` → `POLICY_DENY`), **형식을 못 알아본
경우는 여전히 fail-open** 이라 경고 없이 `POLICY_ALLOW` 이거나 더 약한 액션이 된다.

> (2026-08-26 확인 — fail-close 가 **`ENOENT` 까지 막아 `create`/`rename_to` 가 전부 `EACCES`**
> 였다. 마운트에서 새 파일·폴더를 만들 수 없었고 e2e `07` 6건이 여기서 났다. `ENOENT` 를
> `ENODATA` 와 같이 통과로 바꿔 해결했다(`fuse_passthrough.c:487`). 상속은 그대로라
> `deny` 폴더 안 생성은 계속 막힌다.)

---

# 발견 목록

| ID | 심각도 | 항목 | 위치 |
|---|---|---|---|
| F-1 | ✅ | ~~`setxattr`/`removexattr`에 정책 검사 없음~~ → **해결됨.** 정책 xattr 은 이름만 보고 `-EACCES`, 그 외 이름은 `check_modification_policy` 를 탄다. **2026-08-26 e2e `07` 케이스 6 이 `★ FIXED` 로 확인해 `qa_known_fail` 래퍼를 벗겼다 — 되돌아가면 바로 FAIL 로 잡힌다** | `fuse_passthrough.c:1549`, `:1637` |
| F-2 | ✅ | ~~정책 xattr이 4095바이트를 넘으면 전부 무시~~ → **2026-08-25 확인, 해결됨.** 크기 조회 후 `malloc`, 읽기 실패는 `POLICY_DENY`(fail-close). 길이 상한이 없어졌다 | `fuse_passthrough.c:484-520` |
| F-3 | ✅ | ~~동순위(`deny` vs `deny+hide`) 충돌이 작성 순서로 결정됨~~ → **2026-08-25 확인, 해결됨.** `DENY_HIDE`·`HIDE` 4 / `DENY` 3 으로 분리. **`docs/PolicyPriorityDesign.md` 규칙 3(동급)과는 어긋나므로 설계 문서 쪽을 구현에 맞췄다** | `fuse_passthrough.c:444-467` |
| F-4 | 🔒 | legacy `hide`가 `read_only`를 이겨 "숨김 + 쓰기 가능"이 됨 (2026-09-23 🔒 — 백킹에 손 `setfattr` 해야만 생긴다. 감시는 매트릭스 `D8`) | `policy_eval.c:247`, `fuse_passthrough.c:352` |
| F-5 | 🟠 | 자식의 `auto_run` 한 줄이 부모의 `deny` 상속을 끊음 | `fuse_passthrough.c:508` |
| F-6 | ✅ | ~~`read`에 정책 검사 없음~~ → **2026-08-14 수정됨.** ~~회귀 감시는 아직 없음~~ (2026-09-17 확인 — `test_fuse_integration.c` 어서션이 돌아 매트릭스 `E13` ✅) | `fuse_passthrough.c` `caf_read` |
| F-7 | ✅ | ~~세마포어가 포인터만 보호~~ → **2026-08-25 확인, 해결됨.** `shm_snapshot()` 이 세마포어 안에서 `Context` 를 통째 복사한다 | `fuse_passthrough.c:284` |
| F-8 | ✅ | ~~정책 줄마다 문맥 재조회~~ → **2026-08-25 확인, 해결됨.** 노드당 한 번만 스냅샷을 떠서 모든 줄이 같은 문맥으로 판정된다 | `fuse_passthrough.c:539` |
| F-9 | ✅ | ~~시간 조회 실패 시 노드 정책 전체를 무시~~ → **2026-08-25 확인, 해결됨.** 로그만 남기고 계속 평가한다 — 시간 조건이 없는 줄은 그대로 발동한다 | `fuse_passthrough.c:522-529` |
| F-10 | 🔒 | `strtok_r`가 빈 필드를 삼켜 필드 위치가 밀림 (2026-09-14 범위 밖 — 웹 UI·API 로는 못 만들고 손 `setfattr` 전용. `D9` KNOWN-FAIL 감시만 유지) | `policy_eval.c:183-187` |
| F-11 | ⚪ | **부분 해결.** hide 정책 검사는 추가됨 → 숨긴 파일의 존재·크기는 막힘. **`deny`(hide 아님) 폴더의 `opendir` 통과는 그대로** | `fuse_passthrough.c` `caf_getattr` `caf_opendir` |
| F-12 | 🔒 | `start=9, end=X` 형태는 영구히 매칭되지 않음 (2026-09-14 범위 밖 — API 가 짝 없는 시간을 400 으로 막아 손 `setfattr` 전용. `D12` KNOWN-FAIL 감시만 유지) | `policy_eval.c:53-57` |
| F-14 | ✅ | ~~**문맥이 멈춰도 이미 열어 둔 파일은 계속 읽힌다.**~~ → **2026-09-20 수정·실측 확인.** 캐시 무효화 조건이 값 변화 하나에서 **낡음 전이·스냅샷 실패·분 경계** 넷으로 넓어졌다. 열어 둔 fd 가 1초 안에 `EACCES`. ~~회귀 감시(자동)는 아직 없다~~ (2026-09-23 확인 — 단위 `E26-0~7`·e2e `08_stale_read` 가 우분투에서 PASS, 매트릭스 `E26` ✅) | `fuse_passthrough.c:340`, `policy_eval.c:401` (매트릭스 `E26`) |
| F-17 | 🔒 | **커널 페이지 캐시가 `read` 판정을 우회한다.** FUSE 기본 설정이라 같은 fd 로 같은 오프셋을 다시 읽으면 `caf_read` 가 **호출되지 않는다** — 캐시를 버리면 막히고 안 버리면 계속 읽힌다(2026-09-20 대조 실측). **F-6·F-14 가 둘 다 이 전제 위에 있었다.** `caf_open` 의 `fi->direct_io = 1` 로 닫히나 ~~성능·`mmap` 영향 확인이 필요~~ (2026-09-23 결정 — `direct_io` 는 안 켠다. 범위 밖 한계로 `README.md` 위협 모델에 있다) | `fuse_passthrough.c` `caf_open` (매트릭스 `E27`, P0-38) |
| F-15 | 🟠 | **미리보기와 `auto_run` 이 신선도를 안 본다.** 관문이 C 파서에만 들어가 있어, 문맥이 낡으면 데몬은 차단하는데 웹 UI 는 통과로 표시하고 `auto_run` 은 파일을 계속 연다 | `api_server.py` `_policy_severity()`, `external_app.py` `_parse_policy()` (매트릭스 `F10`·`H19`) |
| F-16 | ✅ | ~~**stale 차단이 팝업에서 구분되지 않는다.**~~ → **2026-09-22 수정됨.** 차단 세 경로(`caf_read`·`caf_open`·`check_modification_policy`)가 전부 판정 액션을 그대로 보내고 `show_popup()` 이 `CONTEXT_TIMEOUT` 을 받아 제목·문구를 가른다. 수신 쪽 `valid_actions` 필터에 넣지 않으면 조용히 사라지므로 같이 고쳤다. ~~**빌드·실행 미실시**~~ (2026-09-23 확인 — 우분투 빌드·`make test-c`·e2e PASS 77 통과. 팝업 창이 실제로 뜨는 것은 GUI 로 따로 보지 않았다) | `fuse_passthrough.c` `caf_open`·`check_modification_policy`, `external_app.py` `show_popup()` |

---

# 상세

## F-1 ✅ 정책을 마운트 통해 지울 수 있다 — 해결됨

> **2026-08-25 소스 확인 — 해결돼 있다.** `caf_setxattr`(`:1549`)·`caf_removexattr`(`:1637`) 이
> `user.cafs.policy` 를 이름만 보고 `-EACCES` 로 막는다(정책은 `api_server.py` 가 백업 경로로 직접 쓴다).
> 다른 이름의 xattr 도 `check_modification_policy` 를 탄다.
> **(2026-08-26 확인 — e2e `07` 케이스 6 이 `★ FIXED` 로 떠서 `qa_known_fail` 래퍼를 벗겼다.
> 이제 되돌아가면 그 자리에서 FAIL 로 잡힌다. 부수 효과로 `cp --preserve=xattr` 도 정책을
> 못 옮긴다 — 마운트 안에서 정책을 복제할 방법은 없다.)**
>
> 아래는 수정 전 기록.


`caf_setxattr`와 `caf_removexattr`는 `resolve_policy()`를 **호출하지 않는다.** 경로만 백업
디렉터리로 바꿔 그대로 통과시킨다.

```c
/* fuse_passthrough.c:1430 */
static int caf_removexattr(const char *path, const char *name)
{
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);
    int result = lremovexattr(fullpath, name);   /* 정책 검사 없음 */
    ...
}
```

**재현 시나리오**

```bash
# 기밀 파일에 deny 정책이 걸려 접근이 막힌 상태
cat /tmp/fuse_mount/secret.pdf          # → Permission denied

setfattr -x user.cafs.policy /tmp/fuse_mount/secret.pdf
cat /tmp/fuse_mount/secret.pdf          # → 열림
```

`deny` 상태에서도 막히지 않는다. `caf_open`만 `-EACCES`를 낼 뿐, xattr 계열 콜백은 정책 평가
경로 자체를 타지 않기 때문이다. 덮어쓰기도 같은 방식으로 가능하다.

```bash
setfattr -n user.cafs.policy -v 'r9|X|X|X|X|X|X|X|show' /tmp/fuse_mount/secret.pdf
```

`show`는 위험도 4로 최상위이며 조상 탐색까지 중단시키므로, 부모 폴더의 `deny`까지 한 번에 무력화된다.

**영향**: 정책 저장소가 정책의 보호를 받지 않는다. 접근 제어 체계 전체가 무효화될 수 있다.

**수정 방향**: `caf_setxattr` / `caf_removexattr` 진입부에서 `name`이 `user.cafs.policy`일 때
`check_modification_policy()`를 태운다. 다만 이렇게 하면 **정책 관리자(API 서버)도 막힌다** —
API 서버는 마운트가 아니라 백업 경로(`/tmp/fuse_root`)에 직접 쓰므로 실제로는 영향이 없다.
이 점을 주석으로 명시해 두는 편이 좋다.

## F-2 ✅ 정책이 많아지면 전부 무시된다 — 해결됨

> **2026-08-25 소스 확인 — 해결돼 있다.** `evaluate_policy_node`(`:484`) 가 `lgetxattr` 로 크기를
> 먼저 물어 `malloc` 하므로 **정책 길이 상한이 없고**, 읽기·할당 실패는 `POLICY_DENY`(fail-close) 다.
> 다만 **ext4 는 xattr 하나가 4KB 를 넘으면 `ENOSPC` 로 저장 자체를 거부**하므로, 실제로 부딪히는
> 증상은 "정책 저장이 500 으로 실패한다" 쪽이다(`D10` 참조 — api_server 의 ENOSPC 처리는 미검증).
>
> 아래는 수정 전 기록.


```c
/* fuse_passthrough.c:383 */
char policy_buf[4096];
ssize_t result = lgetxattr(fullpath, "user.cafs.policy",
                           policy_buf, sizeof(policy_buf) - 1);
if (result <= 0) {
    return POLICY_ALLOW;        /* ← 여기 */
}
```

버퍼보다 큰 xattr을 읽으면 `lgetxattr`은 `-1`(`ERANGE`)을 반환한다. 코드는 이를 "정책 없음"과
구분하지 않고 **`POLICY_ALLOW`로 처리한다.**

**재현 조건**: 한 노드의 정책 줄 합계가 4095바이트를 넘을 때. 9필드 정책 한 줄이 조건값 길이에
따라 대략 40~120바이트이므로, **정책 35~100개 수준에서 도달한다.** BSSID·프로세스 경로 목록을
길게 쓰면 훨씬 빨리 넘는다(`device:` 조건 한 건만으로도 200바이트 이상 가능).

**영향**: 정책을 열심히 걸수록 어느 순간 **조용히 전면 허용으로 뒤집힌다.** 경고도 로그도 없다.
"여러 정책이 적용된 상황"에서 가장 위험한 실패 모드다.

**수정 방향**

```c
ssize_t result = lgetxattr(fullpath, "user.cafs.policy", policy_buf, sizeof(policy_buf) - 1);

if (result < 0) {
    if (errno == ENODATA || errno == ENOTSUP) {
        return POLICY_ALLOW;              /* 정책이 실제로 없음 */
    }
    write_log("[POLICY_NODE] xattr read failed path=%s errno=%d", path, errno);
    return POLICY_DENY;                   /* 읽기 실패는 막는 쪽으로 */
}
```

버퍼를 키우는 것(`8192`, `16384`)은 임계값을 미루는 것일 뿐 해결이 아니다. `size=0`으로 크기를
먼저 조회해 동적 할당하는 편이 확실하다.

## F-3 ✅ 동순위 충돌은 작성 순서가 결정한다 — 해결됨

> **2026-08-25 소스 확인 — 해결돼 있다.** `policy_severity()`(`:444`) 가
> `SHOW` 5 / `DENY_HIDE`·`HIDE` 4 / `DENY` 3 / `READ_ONLY` 2 / `AUTO_RUN` 1 로 나눠
> `deny+hide` 가 `deny` 를 항상 이긴다. **`docs/PolicyPriorityDesign.md` 규칙 3 은 둘을 동급으로 적고
> 있었으므로 설계 문서를 구현에 맞춰 고쳤다**(2026-08-25). `api_server.py` 의 미리보기는 아직
> hide 를 구분하지 않는다 — 아래 F-13 참조.
>
> 아래는 수정 전 기록.


```c
/* fuse_passthrough.c:446 */
if (status != POLICY_ALLOW && rank > best_rank) {   /* 엄격한 > */
    best_status = status;
    best_rank = rank;
}
```

`rank > best_rank`이므로 **동점이면 먼저 나온 줄이 이긴다.** 그런데 `policy_severity()`는
서로 다른 결과를 같은 3점으로 묶는다.

```c
/* fuse_passthrough.c:352 */
case POLICY_DENY:
case POLICY_DENY_HIDE:
case POLICY_HIDE:
    return 3;
```

**충돌 예시** — 같은 파일에 두 정책이 동시에 매칭될 때

```
r1|9|18|X|X|X|X|X|deny|false     ← 차단하되 목록에는 보임
r2|9|18|X|X|X|X|X|deny|true      ← 차단하고 목록에서도 숨김
```

둘 다 위험도 3이다. `r1`이 먼저 있으므로 `POLICY_DENY`가 이기고 **파일은 목록에 보인다.**
순서를 뒤집으면 숨겨진다. 정책 줄 순서는 `api_server.py`가 xattr에 append하는 순서에 달려 있어
관리자가 의도적으로 통제하는 값이 아니다.

**영향**: 같은 조건에 `hide` 옵션만 다른 정책을 두면 결과가 비결정적으로 보인다. 보안 관점에서는
더 강한 쪽(`DENY_HIDE`)이 이겨야 한다.

**수정 방향**: `DENY_HIDE`를 `DENY`보다 한 단계 위로 분리하거나, 동점일 때 더 강한 상태를
선택하도록 `>=`가 아닌 명시적 비교를 넣는다.

```c
| 위험도 | 상태 |
|---|---|
| 5 | POLICY_SHOW |
| 4 | POLICY_DENY_HIDE |
| 3 | POLICY_DENY |
| 2 | POLICY_READ_ONLY |
| 1 | POLICY_AUTO_RUN |
```

## F-4 🔒 `hide`가 `read_only`를 삼킨다 — 범위 밖

legacy 액션 `hide`는 `POLICY_HIDE`(1)를 반환한다.

```c
/* policy_eval.c:247 */
if (strstr(action, "hide")) {
    set_action(out_action, out_action_size, "HIDE");
    return POLICY_HIDE;
}
```

`POLICY_HIDE`는 위험도 **3점**이지만(F-3 인용 코드), 차단 판정에는 들어가지 않는다.

```c
/* fuse_passthrough.c:552 */
static int policy_blocks_modification(int status)
{
    return status == POLICY_DENY ||
           status == POLICY_DENY_HIDE ||
           status == POLICY_READ_ONLY;      /* POLICY_HIDE 없음 */
}
```

`caf_open`(`:1067`), `caf_write`(`:1168`), `caf_truncate`(`:1236`) 모두 마찬가지로
`POLICY_HIDE`를 통과시킨다.

**충돌 예시**

```
r1|9|18|X|X|X|X|X|hide           ← 위험도 3, 접근은 막지 않음
r2|9|18|X|X|X|X|X|read_only      ← 위험도 2
```

위험도 3 > 2이므로 **순서와 무관하게 `hide`가 항상 이긴다.** 결과는 "목록에서 숨겨지되
읽기·쓰기 모두 자유로운" 파일이다. `read_only` 보호가 통째로 사라진다.

~~**도달 경로**: WEB UI는 `hide`를 `deny`+`option=true`로 정규화하므로 이 경로로는 생기지 않는다.
하위호환 파서가 살아 있어(`CLAUDE.md` 정책 포맷 절) **수동 `setfattr`, CLI 설정기, 예전에 작성된
정책**에서 도달한다.~~
(2026-09-23 확인 — 도달 경로가 없다. API 는 `hide` 액션을 400 으로 거부하고(`api_server.py:554`),
CLI 설정기 선택지에 `hide` 가 없으며(`cli_configurator.py:632-649`), 마운트 경유 `setxattr` 은
`-EACCES`, 옛 정책은 `/tmp/fuse_root` 가 재부팅마다 비어 남지 않는다. 남은 입구는 백킹 디렉터리
직접 `setfattr` 뿐이라 D11 과 같은 근거로 **범위 밖(🔒)**. 입력 경로를 넓히면 아래 수정 방향대로 고친다)

**수정 방향**: `POLICY_HIDE`의 위험도를 `READ_ONLY`보다 낮은 1~2로 내리거나, `policy_eval_line`
단계에서 legacy `hide`를 `POLICY_DENY_HIDE`로 승격시킨다(`api_server.py`의 해석과 일치).
후자가 파서 3곳의 의미를 맞추므로 낫다.

## F-5 🟠 자식의 `auto_run`이 부모의 `deny`를 끊는다

`resolve_policy()`는 **비-ALLOW 상태를 처음 만난 노드에서 즉시 멈춘다.**

```c
/* fuse_passthrough.c:505 */
int status = evaluate_policy_node(current_path, local_action);
if (status != POLICY_ALLOW) {
    ...
    return status;        /* 조상 탐색 중단 */
}
```

`POLICY_AUTO_RUN`(위험도 1)도 비-ALLOW이므로 탐색을 멈춘다. 그리고 `auto_run`은 차단 상태가
아니므로 `caf_open`을 통과한다.

**충돌 예시**

```
/기밀/                 →  r1|X|X|X|X|X|X|X|deny        (폴더 차단)
/기밀/보고서.pdf       →  r2|X|X|X|X|X|X|X|auto_run    (자식에 자동실행)
```

`보고서.pdf`를 열면 `resolve_policy`가 자기 자신에서 `AUTO_RUN`을 만나 멈추고, 부모의 `deny`는
**평가되지 않는다.** 파일이 열린다.

**성격**: `docs/PolicyPriorityDesign.md` 규칙 4가 "auto_run으로 자동실행을 지시해놓고 조상 deny에
막히는 자기모순을 피한다"며 **의도한 동작**으로 명시한 부분이다. 버그가 아니라 설계 판단이다.

**다만 위험을 명확히 인지할 필요가 있다**: 위험도 1짜리 정책 한 줄이 위험도 3짜리 부모 정책을
무효화한다. 정책 편집 권한이 있는 사람이면 누구나 `auto_run`으로 차단을 우회할 수 있다.
`show`(위험도 4)는 "명시적 허용"이라는 이름이 그 의미를 드러내지만, `auto_run`은 이름만 봐서는
차단 해제 효과를 예상하기 어렵다.

**권장**: 코드를 바꾸기보다 **문서와 UI에 이 효과를 명시**하고, 정책 미리보기 화면에서
"이 `auto_run`이 상위 `deny`를 무효화합니다" 같은 경고를 띄우는 방향을 검토한다.

## F-6 ✅ 읽기는 문맥 변화를 무시한다 — 해결됨

> **2026-08-24 소스 확인 — 해결돼 있다.** `caf_read` 가 `read_policy_status()` 로 판정해
> `DENY`/`DENY_HIDE` 면 `-EACCES` 를 돌려준다. 아래에서 걱정한 xattr 비용은 캐시로 해결됐다 —
> `(문맥 세대, 경로) → 판정` 을 thread-local 로 기억하고 `ctx_watch()` 가 세대를 올려 무효화한다.
> 폴링이 0.2초이므로 **지연은 최대 0.2초**. **남은 일은 `tests/c/test_fuse_integration.c` 에
> 어서션을 붙이는 것뿐이다**(`E13`).
>
> 아래는 수정 전 기록.


`caf_write`(`:1163`)와 `caf_truncate`(`:1227`)는 매 호출마다 `resolve_policy()`를 다시 부른다.
반면 `caf_read`(`:1117`)는 **정책을 전혀 보지 않는다.**

```c
/* fuse_passthrough.c:1117 */
static int caf_read(const char *path, char *buf, size_t size,
                    off_t offset, struct fuse_file_info *fi)
{
    int fd = (int)fi->fh;
    ssize_t result = pread(fd, buf, size, offset);   /* 정책 검사 없음 */
    ...
}
```

**재현 시나리오**

```
1. 강의실 WiFi 접속 상태 → 강의자료 열기 (open 통과, fd 확보)
2. 강의실을 벗어남 → 문맥 변경, deny 조건 성립
3. 같은 핸들로 계속 read → 전부 성공
```

**영향**: CAAFS의 핵심 가치가 "문맥이 바뀌면 접근이 바뀐다"인데, 읽기 경로에서는 성립하지 않는다.
시연 중 파일을 미리 열어두면 문맥 전환 효과가 나타나지 않는다.

**수정 방향**: `caf_read` 진입부에 `resolve_policy()` 검사를 추가한다. 매 read마다 xattr을 읽게
되므로 비용이 문제라면 `fi->fh`에 마지막 평가 시각과 결과를 캐시하고 1~2초 주기로만 재평가하는
방식을 쓴다.

## F-7 ✅ 세마포어가 포인터만 보호한다 — 해결됨

> **2026-08-25 소스 확인 — 해결돼 있다.** `shm_snapshot()`(`:284`) 이 세마포어를 잡은 채
> `Context` 를 통째로 지역 변수에 복사하고, 판정은 그 사본으로만 한다.
>
> 아래는 수정 전 기록.


```c
/* fuse_passthrough.c:218 */
static Context *shm_read(void)
{
    ...
    sem_wait(shm_sema);
    Context *temp_context = shm_context;   /* 포인터만 복사 */
    sem_post(shm_sema);
    return temp_context;                   /* 잠금 해제 후 반환 */
}
```

주석(`:224-227`)도 "호출 이후 다른 프로세스가 값을 바꿀 수 있다"고 인정하고 있다. 세마포어는
`shm_context` 지역 변수 대입만 감싸며, **실제 필드 읽기는 전부 잠금 밖에서** 일어난다.
`policy_eval.c`의 `wifi_matches()`, `bt_matches()`, `device_matches()` 등이 aggregator의 쓰기와
동시에 실행되면 찢어진 값을 읽을 수 있다.

**수정 방향**: 잠금 안에서 구조체를 통째로 지역 복사한 뒤 그 사본을 평가에 쓴다.

```c
static int shm_snapshot(Context *out)
{
    if (shm_context == NULL || shm_sema == NULL) return -1;
    sem_wait(shm_sema);
    memcpy(out, shm_context, sizeof(Context));   /* 값 복사 */
    sem_post(shm_sema);
    return 0;
}
```

`Context`가 수십 KB라 매 호출 복사가 부담이면, 평가 1회당 한 번만 스냅샷을 뜨고 재사용한다
(F-8과 함께 해결된다).

## F-8 ✅ 정책 줄마다 다른 문맥에서 판정된다 — 해결됨

> **2026-08-25 소스 확인 — 해결돼 있다.** 스냅샷을 **노드당 한 번**(`:539`) 떠서 그 노드의 모든
> 정책 줄이 같은 문맥으로 판정된다.
>
> 아래는 수정 전 기록.


```c
/* fuse_passthrough.c:429 */
while (line != NULL) {
    ...
    Context *context = shm_read();         /* 줄마다 재호출 */
    int status = policy_eval_line(line, current_hour, context, ...);
    ...
}
```

시각(`current_hour`)은 노드당 한 번 구하는데(`:400`), 문맥은 **줄마다** 다시 읽는다. 문맥이
평가 도중 바뀌면 1번 줄은 옛 문맥, 3번 줄은 새 문맥으로 판정되어 **어느 실제 시점에도 존재하지
않은 조합**으로 최종 결과가 정해질 수 있다.

**수정 방향**: `evaluate_policy_node` 진입부에서 스냅샷을 한 번 떠서 루프 전체가 같은 사본을
쓰게 한다. F-7의 `shm_snapshot()`과 자연스럽게 합쳐진다.

## F-9 ✅ 시간 조회 실패 시 개방된다 — 해결됨

> **2026-08-25 소스 확인 — 해결돼 있다.** `get_current_hour()` 가 음수를 돌려줘도 로그만 남기고
> 계속 평가하므로, 시간 조건이 없는 줄(`X`)은 그대로 발동한다. 시간 조건이 있는 줄만 안 맞는다.
>
> 아래는 수정 전 기록.


```c
/* fuse_passthrough.c:402 */
if (current_hour < 0) {
    write_log("[POLICY_NODE] time lookup failed path=%s", path);
    /* 현재 구현은 시간 조회에 실패하면
     * 해당 노드의 정책 전체를 적용하지 않는다. */
    return POLICY_ALLOW;
}
```

주석에 동작이 명시되어 있어 인지된 선택으로 보이나, **방향이 반대다.** 시간을 모르면 시간 조건이
없는 정책(`X|X`)까지 함께 버려진다. WiFi·장치 조건만으로 걸어둔 차단도 같이 풀린다.

**수정 방향**: 시간 조건이 있는 줄만 건너뛰고 나머지는 평가하거나, `POLICY_DENY`로 fail-close 한다.
`time()`이 실패하는 상황 자체가 비정상이므로 후자가 안전하다.

## F-10 🔒 빈 필드가 파싱을 밀어버린다

```c
/* policy_eval.c:183 */
for (char *part = strtok_r(normalized_policy, "|", &saveptr);
     part != NULL && part_count < 10;
     part = strtok_r(NULL, "|", &saveptr)) {
    parts[part_count++] = part;
}
```

`strtok_r`는 **연속된 구분자를 하나로 합친다.** 그런데 정책 포맷은 "빈 값 = 제약 없음"을 허용한다
(`CLAUDE.md` 정책 포맷 절).

**예시** — `process` 필드만 비운 9필드 정책

```
r1|9|18|X|X||X|X|deny
```

| 파서 | 결과 |
|---|---|
| Python `split("|")` | 9개 → `action='deny'` ✅ |
| C `strtok_r` | 8개(`r1,9,18,X,X,X,X,deny`) → 8필드 분기 → **`action="X"`** → `POLICY_ALLOW` ❌ |

C 쪽에서 `action`이 `"X"`로 잡혀 어떤 액션 키워드에도 걸리지 않고 허용으로 끝난다. 미리보기는
"차단"이라 표시하는데 실제로는 열린다.

**도달 경로**: `api_server.py`의 `normalize_policy_value()`(`:952`)가 빈 값을 `"X"`로 바꾸므로
**WEB 경로로는 재현되지 않는다.** 수동 `setfattr`이나 외부 도구로 쓴 정책에서 발생한다.

**수정 방향**: `strtok_r` 대신 구분자를 직접 세는 분할 함수를 쓰거나(빈 토큰 보존), 포맷 문서에서
"빈 값 허용"을 빼고 `X`만 정식으로 인정한다. 후자가 훨씬 간단하다.

## F-11 ⚪ 숨긴 파일의 존재가 드러난다 — 부분 해결

> **2026-08-24 소스 확인 — hide 정책 검사는 있다.** `caf_getattr`·`caf_opendir` 이
> `HIDE`/`DENY_HIDE` 에 `-ENOENT` 를 돌려주므로 **아래 `stat` 시나리오는 성립하지 않는다.**
> 다만 **`deny`(hide 아님) 폴더의 `opendir` 통과는 그대로다** — 정책 검사가 막는 것은 hide 계열뿐.
> 이걸 결함으로 볼지는 "`deny` 는 존재 은닉이 아니다" 라는 이 절의 결론과 같은 문제라 **판단이
> 필요하다.** 어서션도 없다(`E15`).
>
> 아래는 수정 전 기록.


`caf_getattr`(`:695`)과 `caf_opendir`(`:717`)은 정책을 평가하지 않는다.

```bash
ls /tmp/fuse_mount/기밀/          # 정책으로 숨겨져 목록에 없음
stat /tmp/fuse_mount/기밀/secret.pdf   # → 크기·수정시각 그대로 노출
```

`readdir`에서 걸러내도 경로를 정확히 아는 사람에게는 존재·크기·타임스탬프가 보인다. 내용은
`caf_open`이 막으므로 유출되지 않는다.

또한 `deny`가 걸린 **폴더 자체**는 `opendir`이 통과하므로 `cd`와 목록 조회가 가능하다
(자식들은 `readdir`에서 각각 평가된다).

**영향**: 숨김은 "목록에서 안 보임"까지이고 존재 은닉은 아니다. 시연 성격상 실질적 문제는 아니나,
`hide`의 보장 수준을 문서에 정확히 적어두는 편이 좋다.

## F-12 🔒 `start=9, end=X`는 영원히 매칭되지 않는다

```c
/* policy_eval.c:53 */
if (is_no_condition(start_list)) return 1;   /* start=X → 항상 매칭 */
if (is_no_condition(end_list))   return 0;   /* start≠X, end=X → 절대 매칭 안 함 */
```

비대칭이다. `X|X`는 항상 참, `9|18`은 정상 동작, 그런데 `9|X`는 **항상 거짓**이다.
"9시 이후 계속"을 의도해 `9|X`를 쓰면 정책이 조용히 죽는다.

fail-close 방향이라 위험하진 않지만 문서화되어 있지 않다. 포맷 설명에 "`start`와 `end`는 항상
쌍으로 지정하거나 둘 다 `X`" 한 줄을 넣으면 된다.

---

# 올바르게 구현된 부분

공정하게 기록해 둔다. 아래는 코드에서 직접 확인했으며 **추가 조치가 필요 없다.**

| 항목 | 확인 결과 | 위치 |
|---|---|---|
| 2단 우선순위 구조 | 노드 내 위험도 순위 → 노드 간 근접 우선. 설계 문서와 일치 | `:376`, `:482` |
| 폴더 정책 상속 | 대상 → 부모 → 루트까지 정상 순회, 깊이 1024 제한 | `:501-544` |
| 폴더 자신의 `hide` 예외 | 폴더는 숨기지 않고 자식에만 상속 (`!(is_directory && matched_at_self)`) | `:829-832` |
| `show` override | 위험도 4로 최상위, 조상 탐색 중단 → 부모 제한 해제 | `:349`, `:508` |
| 조건 AND 결합 | 시간·WiFi·BT·process·network·device 전부 AND. 하나라도 불일치 시 `POLICY_ALLOW` | `policy_eval.c:217-223` |
| `X` 처리 | `is_no_condition()`이 NULL·빈문자열·`"X"`를 일관되게 무조건 통과 처리 | `policy_eval.c:9-12` |
| 자정 넘는 시간 범위 | `start > end`일 때 `hour >= start \|\| hour <= end`로 정확히 처리 | `policy_eval.c:77-79` |
| 쓰기 계열 차단 | `write`·`truncate`·`unlink`·`rename`·`mkdir`·`rmdir`·`chmod` 모두 정책 검사 경유 | `:559`, `:1154`, `:1220` |
| `read_only` open 플래그 | `(fi->flags & O_ACCMODE) != O_RDONLY`로 쓰기 모드 열기만 차단, 읽기는 허용 | `:1077-1086` |

---

# F-13 🟠 웹 UI 미리보기가 hide 를 우선순위에서 빼고 본다

> **2026-08-25 신규.** F-3 을 C 쪽에서 고치면서 생긴 어긋남이다.

`api_server.py:_policy_severity()` 는 `show` 4 / `deny` 3 / `read_only` 2 / 그 외 0 이며
**`option`(hide)을 보지 않는다.** 반면 데몬은 `DENY_HIDE` 를 `DENY` 위(4 대 3)로 친다.

한 파일에 `deny` 와 `deny+hide` 가 동시에 걸려 둘 다 매치되면,
**데몬은 항상 `deny+hide` 로 판정하지만 미리보기는 목록 순서에 따라 `deny` 를 "지금 이기는 줄"로
표시할 수 있다.** 차단 여부는 같으니 접근 제어가 뚫리지는 않고, **화면 설명만 틀린다.**
`auto_run` 이 0 인 것은 의도된 모델이다(`docs/PolicyPriorityDesign.md` "웹 UI 미리보기와의 관계").

고치려면 `_policy_severity()` 가 `policy.get("option")` 을 보고 `deny+hide` 를 4 로 올리면 된다.

**같은 함수에 신선도 문제도 있다**(2026-09-20 — F-15). 미리보기는 문맥 갱신시간을 보지 않아,
감지기가 멎으면 데몬이 차단하는 파일을 "통과" 로 표시한다. 둘을 한 번에 고치는 편이 낫다.

---

# 권장 수정 순서

```
1. [닫힘] F-10 / F-12 / D11  policy_eval.c 필드 파싱      ← 2026-09-14 범위 밖(🔒). 아래 참조
2. [닫힘] F-4   legacy hide → DENY_HIDE 승격             ← 2026-09-23 범위 밖(🔒). 도달 경로 없음
3. F-13  미리보기 severity 에 hide 반영            (10분)   ← 화면과 실제를 맞춘다
4. 회귀 감시 붙이기 (E13·E14·E15·E21~E23)          (2~3시간) ← 고쳐진 것들이 다시 깨져도 모른다
5. F-5   문서·UI 경고 추가 (코드 변경 아님)         ← 설계상 의도라 코드는 그대로 둔다
6. F-11 잔여  deny 폴더의 opendir                  (20분)
```

(2026-09-20 추가 — 신선도 3건이 이 순서 앞에 온다. **F-14 가 먼저다**(1시간, 우회 구멍),
그다음 F-15 를 F-13 과 묶어 고치고, F-16 은 팝업 문구라 마지막이다.
`기타/할일_원본/고칠것_우선순위.md` 31·33·32 와 같은 것이다)

**남은 위험의 성격이 바뀌었다.** 2026-08-25 이전에는 "막아야 할 걸 못 막는다"였고,
지금은 **"정책이 의도와 다르게 해석된다"**(~~F-10·F-12·D11·~~F-4) 와 **"고친 게 다시 깨져도 모른다"**
(어서션 없음) 둘이다. ~~1·4 번이 우선이다.~~

> **2026-09-14 — 1번이 통째로 빠졌다.** F-10(D9)·F-12(D12)·D11 셋 다 범위 밖(🔒)이다.
> 입구가 손 `setfattr` 뿐이고 정책 입력 경로는 웹 UI 하나로 상정한다.
> ~~**남은 해석 오류는 F-4 하나**이고, 우선순위는 **2·3·4 번**이다.~~
> (2026-09-23 — F-4 도 🔒 로 닫혀 **남은 해석 오류는 없다.** 우선순위는 3 번(F-13, F-15 와 묶음)이다) 근거는
> `QA/테스트_매트릭스.md` D9·D11·D12 행.

---

# 검증 한계

- **정적 분석만 수행했다.** `make test`나 실제 FUSE 마운트 검증은 하지 않았다
  (프로젝트 규칙상 실행 명령은 사용자가 직접 수행).
- 위 재현 시나리오는 **코드 경로를 근거로 도출한 것**이며 실기 확인은 거치지 않았다.
  특히 F-1과 F-2는 실제 Ubuntu 환경에서 한 번씩 확인해 볼 가치가 있다.
- `tests/c/test_fuse_policy.c` / `test_fuse_integration.c`가 어떤 경우를 이미 덮고 있는지는
  이 문서의 검토 범위에 넣지 않았다. 위 항목 중 상당수는 기존 테스트에 케이스를 추가하는 것만으로
  회귀 방지가 가능하다.
