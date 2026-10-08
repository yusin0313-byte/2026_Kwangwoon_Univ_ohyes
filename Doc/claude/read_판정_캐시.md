# `read` 판정 캐시 — 어떻게 돌고, 무엇을 보는가

**한 줄** — `read` 는 매번 정책을 확인해야 하는데 그게 비싸서 **세대 번호로 캐시**한다.
세대를 올리는 조건은 넷이다 — 문맥 **값** 변화, **낡음 상태** 변화, **스냅샷 실패**,
**분 경계**. 판정이 값·신선도·현재 시각 셋에 의존하므로 값 비교 하나로는 모자란다.
**그리고 이 모든 것은 `caf_read` 가 호출될 때의 이야기다** — 커널 페이지 캐시에서
나오는 읽기는 데몬까지 오지 않는다(§6).

관련 위치 — `src/fuse_passthrough.c` 의 `read_policy_status()`(`:1439`) ·
`ctx_watch()`(`:340`) · `caf_read()`(`:1477`), 신선도 판정은 `src/policy_eval.c:571`,
낡음 마스크는 `policy_context_stale_mask()`(`:401`).
추적은 매트릭스 `E26`(**구현은 됐고 검사가 없어 ⬜ 다**), `기타/할일_원본/고칠것_우선순위.md` P0-31.

---

## 1. 왜 캐시가 필요한가

`caf_read` 는 **매 호출마다** 정책을 확인해야 한다. 이미 열어 둔 파일이라도 문맥이 바뀌면
그 자리에서 막기 위해서다. 열 때 한 번만 보면 "강의실에서 열어 두고 나간" 경우를 못 막는다.

문제는 확인 비용이다. `resolve_policy()` 는 대상 경로에서 시작해 부모, 그 부모, 루트까지
올라가며 **각 노드의 xattr 을 읽는다.**

    read 는 FUSE 요청 단위(보통 128KB)로 쪼개져 온다. 100MB 파일 하나를 읽으면 800번쯤이고, 이건 1초 안에 끝난다. 그 구간에서 미스 1회, 히트 799회다.

    캐시가 없으면 800번 각각이 resolve_policy() 를 돌려 조상까지 lgetxattr 을 한다. 깊이가 4면 3200번의 추가 syscall 이다. 그걸 1회로 줄이는 것이라 이득이 압도적이다.

    정리하면 질문의 직관은 절반 맞다 — 무효화는 자주 일어난다(초당 1회). 다만 그 1초 안에 들어오는 read 가 수백~수천 번이라 비율로는 여전히 99% 이상 히트다. 캐시가 막으려는 건 "오래 재사용"이 아니라 "한 번의 큰 읽기 안에서 같은 판정을 수백 번 반복하는 것" 이다.


```
/a/b/c.txt 를 읽을 때
  ├ /a/b/c.txt  의 user.cafs.policy 조회   ← lgetxattr
  ├ /a/b        의 user.cafs.policy 조회   ← lgetxattr
  ├ /a          의 user.cafs.policy 조회   ← lgetxattr
  └ /           의 user.cafs.policy 조회   ← lgetxattr
```

그리고 `read` 는 한 번만 불리지 않는다. 파일 하나를 통째로 읽으면 **수천 번** 불린다.
매번 위 조회를 반복하면 읽기 성능이 무너진다.

## 2. 어떻게 동작하나

조각이 둘이다.

### 2-1. 세대 번호 — "지금 문맥은 몇 번째 버전인가"

```c
/* fuse_passthrough.c:301 */
static volatile unsigned long ctx_generation = 0;
```

감시 스레드 `ctx_watch()` 가 **0.2초마다** 공유 메모리를 스냅샷 떠서 직전 것과 비교한다.

```c
/* :353 */
if (shm_snapshot(&current) == 0) {
    if (memcmp(&current, &prev, sizeof(Context)) != 0) {
        prev = current;
        ctx_generation++;
    }
}
```

문맥이 한 바이트라도 달라지면 번호가 1 올라간다.

### 2-2. 스레드별 1칸 캐시

```c
/* :1477 (액션 문자열 캐시는 생략) */
static int read_policy_status(const char *path)
{
    static __thread unsigned long cached_generation = 0;
    static __thread time_t cached_at = 0;          /* 캐시한 시각(초) */
    static __thread char cached_path[PATH_MAX] = {0};
    static __thread int cached_status = POLICY_ALLOW;

    unsigned long now_generation = ctx_generation;
    time_t now = time(NULL);

    if (now != (time_t)-1 &&
        now == cached_at &&                        /* 같은 초 안에서만 */
        cached_generation == now_generation &&
        cached_path[0] != '\0' &&
        strcmp(cached_path, path) == 0) {
        return cached_status;          /* 재평가 없이 반환 */
    }

    int status = resolve_policy(path, action, NULL);

    cached_generation = now_generation;
    cached_at = now;
    snprintf(cached_path, sizeof(cached_path), "%s", path);
    cached_status = status;

    return status;
}
```

**`__thread` 인 이유** — FUSE 는 콜백을 멀티스레드로 부른다. 캐시를 공유하면 락이 필요한데,
스레드마다 한 칸씩 나눠 가지면 락 없이 된다. 칸이 하나뿐이라 경로가 바뀌면 그냥 덮어쓴다 —
`read` 는 같은 파일을 연달아 읽는 패턴이라 이것으로 충분하다.

~~**무효화가 시간 기반이 아니라 세대 기반이다.** "몇 초 지났으니 다시 보자"가 아니라
"문맥이 바뀌었으니 다시 보자"다. 그래서 문맥이 안 바뀌면 캐시가 계속 유효하고,
바뀌면 다음 `read` 에서 즉시 재평가된다. 감시 주기가 0.2초이므로 **반영 지연은 최대 0.2초.**~~
(2026-09-23 — 세대만으로는 모르는 변화가 있어 TTL 1초를 더했다. §4-1)

**무효화는 세대 기반이고, TTL 1초가 받친다.** 문맥이 바뀌면 세대가 올라 다음 `read` 에서
바로 재평가한다(최대 0.2초). 세대가 그대로여도 캐시는 **같은 초 안에서만** 쓴다(최대 1초).

## 3. 왜 값 비교만으로는 모자란가

**2026-09-20 이전에는 캐시를 버리는 조건이 `memcmp` 하나였다.** 아래가 그때 뚫려 있던
경로이고, §4 가 지금 어떻게 막는지다. 원리를 먼저 봐야 §4 가 왜 그 모양인지 보인다.

```c
if (memcmp(&current, &prev, sizeof(Context)) != 0)
```

이건 "문맥이 **달라졌나**" 를 묻는다. 그런데 신선도 판정이 알아야 하는 건
"문맥이 **갱신되고 있나**" 다. **두 질문이 다르다.**

`context_aggregator` 가 죽어도 공유 메모리는 그대로 남는다. 마지막에 쓰인 값이 그 자리에
계속 있고, 갱신시각(`*_updated_at`)도 그 값에서 멈춘다. 그러면 이렇게 된다.

```
0.2초마다 스냅샷 → 내용이 전부 같음 → memcmp "같음" → 세대 안 올라감
                                                        ↓
                                           캐시가 유효한 채로 남는다
                                                        ↓
                                        resolve_policy() 를 안 부른다
                                                        ↓
                                  policy_eval.c 의 신선도 관문이 실행되지 않는다
```

**판정 함수는 낡음을 알아볼 능력이 있는데, 그 함수를 부르지 않으니 알아볼 기회가 없다.**
관문이 고장난 게 아니라 호출 경로가 끊긴 것이다.

결과가 이렇게 갈린다.

```
새로 파일을 연다          caf_open 이 resolve_policy 를 직접 부른다  →  관문이 돈다  →  차단
이미 열어 둔 파일을 읽는다  캐시가 유효해 resolve_policy 를 안 부른다  →  통과
```

공격 시나리오가 정확히 후자다 — 강의실에서 파일을 열어 두고, 나가기 전에 aggregator 를
죽인다. 새 파일은 못 열지만 열어 둔 것은 계속 읽힌다.

**감지기 하나만 죽으면 이 문제가 가려진다.** 다른 감지기가 살아서 자기 갱신시각을 계속
바꾸므로 `memcmp` 가 "다름" 이 되고 세대가 올라가기 때문이다. **aggregator 자체가 멎었을
때만** 드러나고, 그래서 발견이 늦었다.

**시간 조건(`start`/`end`/`weekdays`)도 같은 구멍이었다.** 시·분·요일은 콜백 진입 시점에
계산되는데 캐시 히트면 그 계산 자체를 건너뛴다. 문맥이 멈춘 구성에서는 18:00 경계를
넘어도 열어 둔 파일이 계속 읽혔다. **낡음 비트로는 안 덮인다** — 시간 조건만 쓰는 정책은
참조하는 축이 없어 비트가 안 변하기 때문이다. 그래서 §4 에 분 경계가 따로 들어간다.

### 3-1. 반대 방향의 갈래 — 세마포어를 잡은 채 죽는 경우

`shm_snapshot()` 은 `sem_wait(shm_sema)` 로 시작한다(`:287`). aggregator 가 **세마포어를
들고 있는 동안** 죽으면 그 값이 `0` 에 갇혀 `sem_wait` 가 영원히 블록된다.

```
aggregator 가 sem_wait 후 kill -9
        ↓
세마포어가 0 에 갇힌다
        ↓
ctx_watch 스레드가 sem_wait 에서 멈춘다   →  세대가 아예 안 올라간다
resolve_policy() 도 같은 함수를 탄다      →  read 가 통째로 멈춘다
```

**위와 방향이 반대다.** §3 은 "막아야 하는데 통과" 이고, 이쪽은 "통과시켜야 하는데 멈춤"
이다. 세마포어를 들고 있는 구간이 `memcpy` 한 번이라 확률은 낮지만, 걸리면 마운트 전체가
응답하지 않으므로 증상이 훨씬 눈에 띈다.

~~지금 코드에는 이에 대한 대비가 없다(`sem_wait` 에 타임아웃이 없다). 고친다면
`sem_timedwait` 로 바꾸고 실패를 fail-close 로 처리하는 쪽인데, **§4 와 별개 작업이다**
— 이 문서는 §4 만 다룬다.~~
(2026-09-23 구현, 우분투 미확인 — `shm_snapshot()`(`:311`)이 `sem_timedwait` 200ms 뒤 -1 을 돌려준다.
그러면 `ctx_watch` 는 전 축 낡음으로 세대를 올리고, `read` 는 문맥 없이 재평가돼 문맥 조건이 있는
줄만 `DENY`(`CONTEXT_TIMEOUT`)가 된다. 판정마다 200ms 가 걸린다. 쥔 채 죽은 세마포어는 수집기가
다시 뜰 때 `sem_unlink` 로 버린다 — 이때 데몬도 다시 띄워야 한다. 매트릭스 `E30`)

## 4. 어떻게 막는가 (2026-09-20 구현)

`ctx_watch()` 가 매 주기 **낡음 여부를 계산하고, 그 결과가 바뀌면 세대를 올린다.**

**stale(낡음)** — 그 축의 `*_updated_at` 이 임계(BT·device 30 / WiFi·gateway 90 /
process 5초)를 넘었거나 `0`(감지기가 한 번도 안 뜸)·미래인 상태. 값이 틀렸다는 뜻이
아니라 **지금도 맞다고 믿을 근거가 없다**는 뜻이라, 판정은 막는 쪽으로 간다(fail-close).


```c
/* policy_eval.h — 7개 축의 낡음 여부를 비트로 모은다.
   값이 아니라 '상태' 를 비교하기 위한 것. 임계는 판정이 쓰는 것과 같다. */
unsigned int policy_context_stale_mask(const Context *context, time_t now);

/* ctx_watch() 루프 안 (fuse_passthrough.c:356~) */
time_t now = time(NULL);
int snapshot_ok = (shm_snapshot(&current) == 0);

/* 실패하면 current 가 안 채워져 있다 — 값 비교와 prev 갱신을 건너뛴다 */
unsigned int stale = snapshot_ok ? policy_context_stale_mask(&current, now)
                                 : CTX_STALE_ALL;
long minute = (now == (time_t)-1) ? prev_minute : (long)(now / 60);
int value_changed = snapshot_ok &&
                    memcmp(&current, &prev, sizeof(Context)) != 0;

if (value_changed || stale != prev_stale || minute != prev_minute) {
    if (value_changed) prev = current;
    prev_stale = stale;
    prev_minute = minute;
    ctx_generation++;
}
```

무효화 조건을 **값·낡음 상태·스냅샷 실패·분 경계** 넷으로 넓힌 것이다.

**스냅샷 실패도 상태 변화로 센다.** 세마포어 오류 등으로 문맥을 못 읽으면 세대가 올라
다음 `read` 가 `resolve_policy()` 를 타고, 거기서도 못 읽어 `context = NULL` 이 되어
관문이 차단을 낸다(`policy_eval.c:420`). 새 차단 로직이 아니라 **기존 fail-close 경로에
연결만 한 것**이다.

**분 경계는 시간 조건용이다.** 정책의 시간 해상도가 1분이므로 1분 무효화면 놓치는
경계가 없다. 열려 있는 경로당 1분에 재평가 1회가 늘어난다.

**차단 사유도 같이 캐시한다.** `read_policy_status()` 가 액션 문자열을 한 칸 더 들고
있어 `caf_read` 가 로그와 팝업에 그대로 넘긴다 — `CONTEXT_TIMEOUT` 인지 정책 차단인지
구분된다. **`caf_open` 과 `check_modification_policy` 는 아직 `DENY_ACCESS` 고정**이라
파일을 *열* 때 막히면 이유가 안 보인다(`기타/할일_원본/고칠것_우선순위.md` P2-32).

**같은 블록의 `pending = 1` 도 함께 세팅되어 Nautilus 새로고침 신호가 나간다 — 의도한
것이다.** 낡아서 차단되면 `hide` 가 걸린 항목이 목록에서 사라져야 하므로 화면도 갱신돼야
한다. 이 줄을 "신선도와 무관한 부작용" 으로 보고 떼어내면 **판정은 바뀌었는데 화면만 옛
목록으로 남는다.**
임계값은 `policy_eval.c:381-385` 에 있고, **그것을 쓰는 함수를 하나 노출해 쓴다 —
상수를 복사하지 않는다.** `policy_context_stale_mask()` 가 판정과 같은
`timestamp_expired()` 를 부른다.

**확인됨**(2026-09-20) — `make qa` PASS 69 / FAIL 0, 열어 둔 fd 가 문맥이 낡자 1초 안에
`EACCES` 로 막혔다. 매트릭스 `E26` 이 여전히 ⬜ 인 것은 **자동 검사가 없어서**다.
**고칠 때는 `make clean` 과 `make -C tests/c clean` 을 먼저** — 두 Makefile 다 헤더
의존성이 없어 그냥 돌리면 옛 오브젝트로 통과한다.

### 왜 이 방법인가

**기존 구조를 그대로 쓴다.** 캐시 무효화 지점이 `ctx_generation` 한 곳이고 그걸 올리는
곳도 `ctx_watch()` 한 곳이라, 고칠 자리가 한 군데로 모인다. `caf_read` 와
`read_policy_status()` 는 손대지 않는다. 캐시가 무효화되면 `resolve_policy()` 가 돌고
그 안의 관문이 알아서 차단한다 — **이미 있는 판정 로직을 다시 태우는 것**이지
차단 로직을 새로 쓰는 게 아니다.

**상태가 바뀌는 순간에만 세대가 오른다.** 비트마스크를 비교하므로 한 번 낡은 뒤에는
계속 낡아도 세대가 안 오른다. 매 주기 세대를 올리는 방식이면 `read` 마다 조상 xattr 을
다시 훑게 되어 §1 의 비용이 그대로 돌아온다. **"낡았으면" 이 아니라 "낡음 상태가
바뀌었으면" 이다** — 리뷰에서 가장 먼저 볼 지점이다.

**판정 기준이 한 곳에 남는다.** 임계값을 `fuse_passthrough.c` 에 복사하면 `policy_eval.c`
와 어긋날 수 있고, 그 어긋남은 "캐시는 유효하다고 보는데 판정은 차단" 처럼 조용히 나타난다.

**지연이 기존과 같다.** 감시 주기가 0.2초이므로 낡음 반영도 최대 0.2초다. 별도 타이머나
스레드가 필요 없다.

### 고려했다가 접은 것

**`read` 마다 시각을 직접 확인** — 캐시를 쓰기 전에 `now - updated_at` 을 보고 임계를
넘었으면 재평가한다. 정확하지만 **어느 축을 볼지 알려면 그 경로의 정책을 이미 파싱해야
한다.** 그걸 알려고 `resolve_policy()` 를 부르면 캐시가 무의미해진다. 캐시에 "이 판정이
참조한 축" 을 같이 저장해 풀 수는 있으나 `read_policy_status()` 와 `resolve_policy()`
양쪽의 반환 형태를 바꿔야 한다. 얻는 정확도 차이는 최대 0.2초라 값어치가 없다.

~~**캐시에 만료 시간** — 몇 초 지나면 무조건 버린다. 단순하지만 문맥이 멀쩡할 때도 주기적으로
재평가해 비용을 늘리고, 그러면서도 만료 주기보다 짧은 창에서는 여전히 통과한다.
세대 기반이 이미 정확한데 시간 기반으로 되돌릴 이유가 없다.~~
(2026-09-23 — 채택했다. "세대 기반이 이미 정확하다" 는 전제가 틀렸다 — 정책 변경과
`ctx_watch` 정지는 세대로 안 잡힌다. 세대를 대체한 것이 아니라 보조로 더했다. §4-1)

### 4-1. 세대가 모르는 변화 — TTL 1초

세대는 `ctx_watch()` 가 **문맥**을 보고 올린다. 그래서 문맥 밖의 변화는 세대로 안 잡힌다.

| 변화 | 왜 세대가 안 오르나 | TTL 없을 때 | TTL 1초 |
|---|---|---|---|
| 웹 UI 로 **정책을 바꿈** (`E28`) | `api_server.py` 가 백킹 파일에 직접 써서 데몬이 모른다 | 분 경계까지 최대 1분 | 최대 1초 |
| **`ctx_watch` 가 멈춤** (`E29`) | 세대를 올리는 주체가 없다(`pthread_create` 실패) | **첫 판정이 영구 유지 — fail-open** | 최대 1초 뒤 `resolve_policy()` 가 직접 신선도를 보고 차단 |

```
read 요청
  ├ 세대 같음 && 경로 같음 && 같은 초  →  캐시 반환
  └ 하나라도 다름                      →  resolve_policy()  (문맥·정책·시각 전부 새로 봄)
```

**비용은 사실상 그대로다.** 재판정은 `read` 가 들어올 때만 하므로 상한이 "초당 1회 ×
읽는 중인 스레드 수" 다. 전체 스택(`./test.sh run`)에서는 `process_detector` 가 1초마다
보내 세대가 이미 매초 오르고 있어 부하 차이가 없다 — §1 의 "초당 1회 무효화" 가 이것이다.
달라지는 것은 감지기 없이 문맥이 조용한 구성(`./test.sh webui`, `fake_context.py`)뿐이다.

**1초인 이유** — `ctx_watch` 폴링(0.2초)보다 짧게 잡을 이유가 없고, 가장 짧은 stale
임계(process 5초)보다 충분히 짧다. `time()` 이 초 해상도라 실제 수명은 0~1초다.
`time()` 이 `-1` 이면 캐시를 쓰지 않는다.

**세마포어가 붙잡혀 `ctx_watch` 가 멈춘 경우는 여기서 못 닫는다** — `resolve_policy()` 의
`shm_snapshot()` 도 같이 블록되므로 fail-open 이 아니라 `read` 가 멈춘다. §3-1 소관.

확인: 단위 `tests/c/test_fuse_integration.c` 의
`test_read_cache_expires_without_generation_change()`, e2e `QA/e2e/08_stale_read.sh` 케이스 6.
2026-09-23 우분투 확인 — 둘 다 PASS. e2e 에서 정책을 건 뒤 0.4초 만에 막혔다.
계획서 `plans/PLAN_read캐시_TTL_2026-09-23.md`.

## 5. 어떻게 확인하나

`QA/tools/fake_context.py --stale` 이 **값은 그대로 두고 갱신시각만** 과거로 민다.

```bash
# 1. 조건이 맞는 문맥
python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF

# 2. 파일을 연 채로 둔다 (read 가 통과하는 상태)

# 3. 값은 그대로, 감지기만 멎은 것으로
python3 QA/tools/fake_context.py --wifi AA:BB:CC:DD:EE:FF --stale wifi

# 4. 같은 파일을 계속 읽는다 → 막히면 정상, 읽히면 회귀다
#    (반영은 감시 주기만큼 걸린다 — 최대 0.2초)
```

막혔을 때 `fuse_log.txt` 에 `[BLOCK] op=read ... action=CONTEXT_TIMEOUT` 이 남는다.
`action=DENY_ACCESS` 면 낡음이 아니라 정책 조건에 걸린 것이다.
`[FUSE] Context changed. generation=N stale=0x..` 로 어느 축이 낡았는지 본다
(bit0 wifi · bit1 bt · bit2 process · bit3 device · bit4 gateway ·
bit5 connected_wifi · bit6 connected_bt).

**자동 검사도 있다**(2026-09-22 추가) — 단위는 `tests/c/test_policy_edge.c` 의 `E26-0~7`
(낡음 마스크의 축 독립성·임계 경계·`0`·미래·`NULL`), e2e 는 `QA/e2e/08_stale_read.sh` 가
열어 둔 fd 를 잡고 `QA/tools/stale_read_probe.py` 로 캐시를 버리며 읽는다.
(2026-09-23 확인 — 단위 `E26-0~7` 전부 PASS, `08_stale_read` 케이스 1~6 PASS)

### 5-1. 페이지 캐시를 버리지 않으면 이 시험이 통과해 버린다

**`tail -f` 나 파이썬 파일 객체로 그냥 반복해서 읽으면 낡아도 계속 읽힌다.** 결함이
아니라 시험 방법의 문제 — 정확히는 **§6 의 한계**다. 커널이 캐시된 페이지로 응답하면
`caf_read` 가 아예 호출되지 않아 판정할 기회가 없다.

```python
fd = os.open('/tmp/fuse_mount/test.txt', os.O_RDONLY)   # 신선할 때 연다
os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)      # 매번 캐시를 버려야 한다
os.pread(fd, 16, 0)
```

`fadvise` 가 안 먹으면 `sudo sysctl vm.drop_caches=3` 으로 통째로 떨어뜨린다.
**정책이 걸려 있는지도 먼저 본다** — 없으면 낡든 말든 통과가 정상이다.

```bash
getfattr -d /tmp/fuse_root/test.txt
grep -E "POLICY_NODE|POLICY_RESOLVE" fuse_log.txt | tail -5
```

## 6. 무엇이 여전히 뚫려 있나 — 페이지 캐시 (`E27`)

**§4 가 막는 것은 데몬까지 내려오는 `read` 뿐이다.**

FUSE 는 기본적으로 커널 페이지 캐시를 쓴다. 한 번 읽은 페이지는 커널이 들고 있다가
다음 요청에 바로 답하므로, **같은 fd 로 같은 오프셋을 다시 읽으면 데몬이 호출되지 않는다.**

```
같은 fd 로 반복 read
  ├ 캐시 미스 → FUSE 로 내려감 → caf_read → 판정 → 막힌다
  └ 캐시 히트 → 커널이 바로 응답  →  판정 없음  →  읽힌다
```

2026-09-20 대조 실측이 이것을 그대로 보여준다 — 같은 정책·같은 문맥·같은 코드인데
`posix_fadvise(DONTNEED)` 를 넣으면 1초 만에 막히고, 빼면 계속 읽힌다.

**공격 시나리오가 정확히 여기에 걸린다.** `E13`·`E26` 이 막으려던 것은 "강의실에서 파일
열어 두고 나가기" 인데, 작은 문서 파일은 처음 읽힌 뒤 전부 캐시에 남는다. 큰 파일을
순차로 읽거나 메모리 압박으로 캐시가 회수되면 그때는 막힌다.

**이것은 §4 의 결함이 아니라 그 아래 층의 한계다.** `caf_read` 에 정책 검사를 넣은
2026-08-14 부터 같은 전제 위에 있었고, 그동안 아무도 확인하지 않았다.

닫으려면 `caf_open` 에서 `fi->direct_io = 1` 을 켠다 — 한 줄이다. 대신 모든 `read` 가
데몬을 타므로 큰 파일 성능이 떨어지고 `mmap` 이 제한된다(`auto_run` 이 여는 LibreOffice
문서에 영향이 있을 수 있다). ~~**켤지 말지는 아직 정하지 않았다**~~ (2026-09-23 결정 — **안 켠다.**
범위 밖 한계로 두고 `README.md` 위협 모델 "이미 읽어간 데이터" 행이 그 한계다) — `기타/할일_원본/고칠것_우선순위.md` P0-38.

**`--clear` 로는 이 시험이 안 된다.** 값까지 지워지므로 통과했을 때 "조건이 안 맞아서"인지
"낡음을 못 봐서"인지 구분되지 않는다. 값을 남기고 시각만 미는 수단이라야 원인이 하나로
좁혀진다.

현재 상태는 `python3 QA/tools/fake_context.py --show` 의 신선도 블록으로 본다.

---

## 함께 볼 것

| 문서 | 무엇 |
|---|---|
| `Doc/claude/문맥_스냅샷.md` | 판정이 왜 공유 메모리를 복사해서 쓰는가 |
| `plans/PLAN_문맥신선도_2026-09-06.md` | 신선도 판정의 원래 계획. 2단계가 이 문서의 §4 다 |
| `plans/PLAN_read캐시_신선도_2026-09-20.md` | §4 를 실제로 넣은 계획서. 단계·범위 밖 항목 |
| `QA/테스트_매트릭스.md` `E26` | 추적 항목. ~~**구현·실측은 됐고 자동 검사가 없어 ⬜ 다**~~ (2026-09-23 확인 — 단위 `E26-0~7`·e2e `08_stale_read` PASS, ✅) |
| `QA/테스트_매트릭스.md` `E27` | 페이지 캐시 우회 (§6). 🔒 범위 밖. `기타/할일_원본/고칠것_우선순위.md` P0-38 |
| `기타/할일_원본/고칠것_우선순위.md` P0-31 | 우선순위와 육하원칙 정리 |
