0809

정책 만족 시 프로그램이 1회만 실행 하는 것을 확인하였음.(0808, test/expand-test-coverage)

1. 내가 직접 실행한 program A 과 정책을 통해서 실행한 같은 program A' 은 구분되는가?
    구분 되어서 문맥 이탈 시 정책을 통해 실행된 A' 만 종료되는가?

2. 정책은 현재 폴더 와 파일 에 적용이 가능한 것으로 알고있음. 
    같은 문맥에 서로 다른 action을 지정해두면 어떻게 되는가? 충돌하는가? 폴더가 이기는가? 파일이 이기는가?

3. 정책 관련 규칙들은 정리되어있는가?

4. 문맥을 만족하여 정책을 통해 실행한 프로그램 B는 문맥 만족 시 알아서 종료가 잘 되는가 확인됬나?

5. 문맥 만족 정책 실행-> 프로그램 C 실행, 문맥 이탈 (auto-close 미설정), 이후 다시 문맥 만족 시
    프로그램 C'를 켜주는가? 그러면 같은 파일에 대하여 프로그램 2개가 켜져있는 것인가? 이 상황은
    의도한 것인가? 괜찮은 것인가?

6. 정책을 설정한 파일 및 폴더가 이동 및 복제 시 정책도 같이 잘 복사 되는가?

7. 정책이 4096B 를 넘어가게 된다면 더 이상의 정책 적용을 할 수 없음을 알리고 xattr 못하게 설정 
    되어있는가?

8. 현재 wifi detector 에서는 5개 밖에 모니터링 안하는데, aggregator 에서는 5개만 보여주는게 좁아서 그렇지만 wifi detector 에서는 다 보여주게 끔 수정 필요.

9. fuse 실행 후 /tmp/fuse_mount/ 로 mv 나 cp 할 때 에러 발생
{
    ohyes@ohyes-virtual-machine:~$ mv caafs_samples/ /tmp/fuse_mount/
mv: preserving times for '/tmp/fuse_mount/caafs_samples/7월 졸작미팅.pdf': Function not implemented
mv: failed to preserve ownership for '/tmp/fuse_mount/caafs_samples/7월 졸작미팅.pdf': Function not implemented
mv: preserving permissions for ‘/tmp/fuse_mount/caafs_samples/7월 졸작미팅.pdf’: Operation not permitted
mv: preserving times for '/tmp/fuse_mount/caafs_samples/caafs_test.pptx': Function not implemented
mv: failed to preserve ownership for '/tmp/fuse_mount/caafs_samples/caafs_test.pptx': Function not implemented
mv: preserving permissions for ‘/tmp/fuse_mount/caafs_samples/caafs_test.pptx’: Operation not permitted
mv: preserving times for '/tmp/fuse_mount/caafs_samples/fatty-corgi-Zn5chZcnFRA-unsplash.jpg': Function not implemented
mv: failed to preserve ownership for '/tmp/fuse_mount/caafs_samples/fatty-corgi-Zn5chZcnFRA-unsplash.jpg': Function not implemented
mv: preserving permissions for ‘/tmp/fuse_mount/caafs_samples/fatty-corgi-Zn5chZcnFRA-unsplash.jpg’: Operation not permitted
mv: preserving times for '/tmp/fuse_mount/caafs_samples': Function not implemented
mv: failed to preserve ownership for '/tmp/fuse_mount/caafs_samples': Function not implemented
mv: preserving permissions for ‘/tmp/fuse_mount/caafs_samples’: Operation not permitted
}

10. 노틸러스 refresh rate 가 너무 빨라서 더블클릭해서 파일 열려고 하는 클릭이 십힘, 너무 번쩍거림 -> 3초 또는 5초로 완화 필요

---
---

# 9번 답변 — `mv` / `cp` 시 preserve 관련 에러

> 작성: 2026-08-09 / 근거: `src/fuse_passthrough.c` 정적 분석 (실행 검증 없음)

## 요약

**파일은 정상적으로 옮겨진다. 세 줄 다 경고이며 데이터 손실은 없다.**
원인은 **FUSE 콜백 3개가 구현되어 있지 않아서**다. `mv`는 파일을 복사한 뒤 원본의 소유자·권한·시각을
그대로 복원하려 하는데, 그 복원 요청을 받아줄 콜백이 없다.

| 에러 메시지 | errno | 원인 |
|---|---|---|
| `preserving times ... Function not implemented` | `ENOSYS` | `.utimens` 콜백 미등록 |
| `failed to preserve ownership ... Function not implemented` | `ENOSYS` | `.chown` 콜백 미등록 |
| `preserving permissions ... Operation not permitted` | `EPERM` | 위 `.chown` 실패의 **연쇄 결과** (아래 상세) |

## 왜 생기는가

### (1) `.utimens` / `.chown` 미등록 → ENOSYS

`src/fuse_passthrough.c:1455`의 콜백 등록 표에 두 개가 빠져 있다.

```c
static const struct fuse_operations caf_oper = {
    .init, .destroy,
    .getattr, .opendir, .readdir,
    .mkdir, .rmdir,
    .create, .unlink, .rename,
    .open, .read, .write, .truncate, .release,
    .chmod,                          /* ← chmod 는 있음 */
    .setxattr, .getxattr, .listxattr, .removexattr
};                                   /* ← .chown, .utimens 없음 */
```

libfuse는 등록되지 않은 연산에 대해 커널에 `-ENOSYS`를 돌려준다. 이것이 그대로
`Function not implemented`로 표시된다.

`mv`가 다른 파일시스템으로 옮길 때의 동작 순서는 이렇다.

```
1. create + write   → 데이터 복사        ✅ 성공 (.create/.write 구현됨)
2. chown            → 소유자 복원        ❌ ENOSYS  "failed to preserve ownership"
3. 권한 복원         → 아래 (2) 참조      ❌ EPERM   "preserving permissions"
4. utimensat        → 시각 복원          ❌ ENOSYS  "preserving times"
5. unlink(원본)      → 원본 삭제          ✅ 성공
```

1번과 5번이 성공하므로 **이동 자체는 완료된다.** `mv`는 2~4번 실패를 치명적 오류로 보지 않고
경고만 출력한다(`--preserve`를 강제한 `cp -p`와 달리 `mv`는 `require_preserve`가 꺼져 있다).

### (2) 권한 복원이 EPERM 인 이유 — `chmod`는 구현돼 있는데도 실패

`caf_chmod`는 `:1293`에 정상적으로 구현되어 있다. 그런데도 `Operation not permitted`가 나온다.
2번(`chown`)이 실패한 것의 연쇄 결과로 보는 것이 가장 자연스럽다.

```
데몬은 sudo 로 실행된다 (Run_All.sh:101)
   → caf_create 가 만든 파일의 소유자 = root:root

chown 이 ENOSYS 로 실패
   → 소유자가 ohyes 로 바뀌지 못하고 root 인 채로 남음

ohyes 가 root 소유 파일의 권한을 바꾸려 함
   → 소유자도 아니고 CAP_FOWNER 도 없음 → EPERM
```

권한 복원은 내부적으로 POSIX ACL(`system.posix_acl_access` xattr) 설정을 먼저 시도하는데,
이 경로에서 소유자 검사에 걸리면 `chmod` 폴백으로 내려가지 않고 그대로 EPERM을 보고한다.
그래서 **`caf_chmod`까지 도달하지 못한 채** 실패했을 가능성이 높다.

> **확인 방법**: 작업 디렉터리의 `fuse_log.txt`에서 `op=chmod` 줄을 찾아본다.
> - 줄이 **없으면** → 데몬에 도달조차 못 함. 위 소유자 문제가 맞다.
> - 줄이 **있고** `errno=1`이면 → 백업 파일에 대한 `chmod()` 자체가 실패한 것이므로
>   `/tmp/fuse_root` 쪽 소유권·마운트 옵션을 따로 봐야 한다.

## 해결

### 방법 A — 콜백 2개 구현 (권장, 근본 해결)

`.chown`을 구현하면 (2)의 EPERM도 함께 사라질 가능성이 높다. 소유자가 정상적으로 `ohyes`로
바뀌면 이후 권한 변경이 허용되기 때문이다.

`src/fuse_passthrough.c`의 `caf_chmod`(`:1293`) 바로 아래에 추가한다. 필요한 헤더
(`<fcntl.h>`, `<sys/stat.h>`, `<unistd.h>`, `<sys/types.h>`)는 이미 전부 include되어 있다.

```c
/*
 * 소유자 변경. mv/cp 가 원본 소유자를 복원할 때 호출한다.
 * 심볼릭 링크 자체를 대상으로 하도록 lchown 을 쓴다.
 */
static int caf_chown(const char *path,
                     uid_t uid,
                     gid_t gid,
                     struct fuse_file_info *fi)
{
    (void)fi;

    /* 메타데이터 변경도 deny/read_only 정책의 적용 대상으로 본다 */
    int policy_result = check_modification_policy("chown", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int result = lchown(fullpath, uid, gid);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
    }

    log_result("chown", path, result);

    return result;
}

/*
 * 접근/수정 시각 변경. mv/cp -p 및 touch 가 호출한다.
 * ts[0]=atime, ts[1]=mtime. UTIME_NOW / UTIME_OMIT 는 utimensat 이 알아서 처리한다.
 */
static int caf_utimens(const char *path,
                       const struct timespec ts[2],
                       struct fuse_file_info *fi)
{
    (void)fi;

    int policy_result = check_modification_policy("utimens", path);

    if (policy_result < 0) {
        return policy_result;
    }

    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    int result = utimensat(AT_FDCWD,
                           fullpath,
                           ts,
                           AT_SYMLINK_NOFOLLOW);

    if (result == -1) {
        result = -errno;
    } else {
        result = 0;
    }

    log_result("utimens", path, result);

    return result;
}
```

등록 표(`:1455`)에 두 줄을 넣는다.

```c
    .chmod           = caf_chmod,
    .chown           = caf_chown,      /* 추가 */
    .utimens         = caf_utimens,    /* 추가 */
```

`check_modification_policy()`를 태우는 이유는, 이 둘이 **파일 메타데이터를 바꾸는 연산**이기
때문이다. `deny`/`read_only`가 걸린 파일의 시각이나 소유자를 마운트를 통해 바꿀 수 있으면
정책이 반쪽이 된다. 기존 `unlink`/`rename`/`chmod`와 같은 취급이다.

### 방법 B — 우회 (지금 당장 파일만 옮기면 될 때)

`mv` 대신 `cp`(`-p` 없이) + `rm`을 쓰면 preserve 시도 자체가 없어 경고가 나오지 않는다.

```bash
cp -r caafs_samples/ /tmp/fuse_mount/
rm -rf caafs_samples/
```

`-a`나 `-p`는 preserve를 강제하므로 쓰지 말 것. `cp -a`는 `require_preserve`가 켜져 있어
경고가 아니라 **실제 실패**로 처리된다.

### 참고 — 함께 빠져 있는 콜백들

같은 이유로 아래 연산도 현재 `ENOSYS`를 반환한다. 데모 범위에서는 문제되지 않으나,
일반 파일시스템처럼 쓰려면 언젠가 필요하다.

| 콜백 | 빠지면 안 되는 상황 |
|---|---|
| `.access` | `access(2)` 기반 권한 사전 확인. 없으면 커널이 `getattr`로 대체 판단 |
| `.statfs` | `df`, 일부 GUI 파일 관리자의 여유 공간 표시 |
| `.flush` / `.fsync` | 명시적 동기화 요청. 데이터 유실 위험보다는 호환성 문제 |
| `.symlink` / `.readlink` / `.link` | 심볼릭·하드 링크 생성·해석 |
| `.fallocate` | `posix_fallocate` 사용 프로그램 |

## 정리

- **에러 원인**: `.chown` / `.utimens` 콜백 미구현(ENOSYS), 그로 인해 소유자가 root로 남아
  권한 복원까지 연쇄 실패(EPERM)
- **피해**: 없음. 경고일 뿐이며 파일 이동은 완료된다 (`ls`로 확인 가능)
- **해결**: `caf_chown` / `caf_utimens` 구현 + 등록 표에 2줄 추가. 정책 검사를 함께 태울 것
- **급하면**: `mv` 대신 `cp -r` + `rm -rf`

> 참고: `.setxattr` / `.removexattr`에 정책 검사가 없는 문제는 별도 건이다.
> `Doc/claude/FUSE_정책_로직_검증.md`의 **F-1**을 참조.

---
---

# 1~6번 답변 + xattr 유실 대응

> 작성: 2026-08-11 / 브랜치 `test/expand-test-coverage`
> 근거: `src/external_app.py`, `src/fuse_passthrough.c`, `src/policy_eval.c`,
> `src/backend/api_server.py`, `docs/PolicyPriorityDesign.md`, `Doc/claude/*` 정적 분석
> **실행 검증은 하지 않았다.** "미검증"이라고 적은 항목은 Ubuntu 리허설에서 확인해야 한다.

## 한눈에 보기

| # | 질문 | 답 |
|---|---|---|
| 1 | 직접 실행한 A와 정책 실행 A' 구분되나 | 🟠 **시도는 한다. 자주 실패한다.** 실패하면 `pkill`이 A까지 죽인다 |
| 2 | 폴더 vs 파일 정책 충돌 | ✅ **충돌 아님. 가까운 쪽(파일)이 이긴다.** 단 함정 4가지 |
| 3 | 정책 규칙 정리돼 있나 | 🟠 **개발자용은 있다. 사용자용 한 장 요약이 없다** |
| 4 | auto_close 실제로 닫히나 | 🔴 **미검증.** 자동 테스트는 전부 모킹 |
| 5 | auto_close 미설정 재진입 시 중복 실행 | 🔴 **다시 연다. 설계 의도는 맞으나 조합이 위험하다** |
| 6 | 이동·복사 시 정책 따라가나 | 🟠 **`mv`는 O, `cp`는 X.** 상속 정책은 이동으로 영구 소멸 |
| + | USB 반출 시 xattr 소멸 | 🔴 **따라가게 만드는 것은 불가능.** 예방+경고+기록 3층 권장 |

---

# 1번 — 직접 실행한 A와 정책으로 실행한 A'는 구분되는가

## 결론

**구분하려는 로직은 있으나, 가장 흔한 상황에서 실패한다. 실패하면 A까지 같이 종료된다.**

## 어떻게 구분하려 하는가

`external_app.py`의 `open_auto_run_session()`(`:230`) → `find_opened_window()`(`:197`)

```
1. 실행 직전   list_open_windows()  로 현재 X11 창 목록 스냅샷
2. 실행        subprocess.Popen(["xdg-open", file_path])
3. 4초간 폴링   새로 생긴 창(= 스냅샷에 없던 창)만 후보로 추림
                ├ (a) 제목에 파일명 또는 확장자 뺀 이름이 들어간 창이 정확히 1개  → 그것
                ├ (b) 창의 pid == xdg-open 의 pid 인 창이 정확히 1개            → 그것
                └ (c) 새 창이 통틀어 1개                                        → 그것
4. 저장        session["window_id"] 로 기록 → auto_close 때 wmctrl -ic 로 그 창만 닫음
```

**단, 이 추적은 `auto_close=true`일 때만 돈다** — `track_window=policy.get("auto_close", False)`
(`:409`). `auto_close`를 안 걸면 창을 아예 추적하지 않으므로 **구분 자체를 시도하지 않는다.**

## 어디서 깨지는가

### (1) `xdg-open`의 pid는 뷰어의 pid가 아니다 → (b)가 거의 항상 0건

`xdg-open`은 실제 핸들러(`gio open` → `.desktop`의 `Exec`)를 띄우고 **즉시 종료한다.**
`wmctrl -lpx`가 보고하는 창의 pid는 살아 있는 뷰어 프로세스이므로 둘은 일치하지 않는다.
즉 실질적으로 **(a) 제목 매칭에만 의존**한다.

### (2) 같은 파일을 이미 열어둔 상태 → (a)도 무너진다

```
사용자가 report.pdf 를 직접 염     → 창 제목 "report.pdf — 문서 뷰어"
문맥 진입, 정책이 같은 파일을 염   → xdg-open
                                     └ Evince/LibreOffice/gedit 은 단일 인스턴스라
                                       새 창을 안 만들고 기존 창을 포커스만 한다
                                       → 새 창 0개 → 후보 없음 → 4초 대기 후 None
```

새 창이 생기더라도 제목이 같으므로 `title_matches`가 2개 이상이 되어 `len()==1` 조건에
걸리고, **전부 탈락한다.**

### (3) window_id를 못 잡으면 `pkill -f` 폴백이 A까지 죽인다

`close_auto_run_process()` `:271-273`

```python
if not window_closed:
    subprocess.run(["pkill", "-f", file_path], ...)
```

`pkill -f`는 **명령줄에 그 경로 문자열이 들어간 모든 프로세스**를 죽인다. 사용자가 직접 연 A도
같은 경로를 인자로 갖고 있으므로 **같이 죽는다.** 여기서 구분이 완전히 무너진다.

`REMAINING_WORK.md` B-1이 이미 "3단계까지 가면 의도치 않은 프로세스가 종료될 수 있다"고
지적한 부분이며, **위 (1)(2) 때문에 3단계로 내려갈 확률이 생각보다 높다.**

## 정리

| 상황 | A'만 닫히나 |
|---|---|
| A를 안 열어둔 상태 + 새 창을 만드는 앱 + wmctrl 있음 | ✅ 대체로 성공 |
| A를 이미 열어둔 상태 (같은 파일) | ❌ 창 특정 실패 → pkill → **A도 죽음** |
| 단일 인스턴스 앱이 창을 재사용 | ❌ 위와 동일 |
| Wayland 세션 (wmctrl 무력) | ❌ 항상 pkill |
| `auto_close=false` | — 애초에 닫지 않음 (추적도 안 함) |

## 개선 방향

| 방법 | 내용 | 난이도 |
|---|---|---|
| **최소 조치** | `pkill -f` 폴백 제거 또는 "실행 시각 이후 생성된 pid"로 좁히기. 그대로 두면 사용자 작업 창이 예고 없이 죽는다 | 낮음 |
| 프로세스 그룹 분리 | `xdg-open` 대신 `setsid`로 띄우고 프로세스 그룹 단위로 종료 (`os.killpg`). 단 단일 인스턴스 앱에는 무효 | 낮음 |
| 핸들러 직접 실행 | `xdg-mime query default` → `.desktop`의 `Exec`을 직접 `Popen` → 자식 pid를 확보. 단일 인스턴스 앱은 여전히 문제 | 중 |
| 별칭 경로로 열기 | A'만 다른 경로(`/tmp/fuse_mount/.caafs_auto/report.pdf`)로 열어 제목·명령줄을 다르게 만든다. **가장 확실하지만** `.symlink`/`.link` 콜백이 미구현이라 현재 불가 (9번 답변 "함께 빠져 있는 콜백들" 참고) | 높음 |

**실행 검증 필요** — `REMAINING_WORK.md` B의 미소진 체크박스 그대로다.

---

# 2번 — 폴더와 파일에 서로 다른 action을 걸면

## 결론

**충돌이 아니다. 규칙이 명확히 정해져 있고, 파일(가까운 노드)이 이긴다.**

## 두 가지 다른 판정 축

이걸 섞으면 헷갈린다. **완전히 다른 두 규칙**이다.

```
[축 A] 노드끼리  (파일 vs 폴더 vs 조부모)  →  거리(구체성) 우선
       resolve_policy()  fuse_passthrough.c:613
       대상 → 부모 → 조부모 → … → 루트 순으로 올라가다가
       비-ALLOW 상태를 처음 만난 노드에서 즉시 멈춘다 (:639)
       ★ 위험도는 여기서 전혀 쓰이지 않는다

[축 B] 한 노드 안 (같은 파일의 여러 정책 줄)  →  위험도 우선
       evaluate_policy_node()  fuse_passthrough.c:478
       매치된 줄들 중 policy_severity() 가 가장 높은 것 (:445)
       show 5 > deny+hide/hide 4 > deny 3 > read_only 2 > auto_run 1
```

## 조합별 결과표

| 폴더 정책 | 파일 정책 | 최종 결과 | 이유 |
|---|---|---|---|
| `deny` | `read_only` | **read_only** | 파일에서 멈춤 |
| `deny` | `show` | **허용** | 파일에서 멈춤 (`show`의 본래 용도) |
| `read_only` | `deny` | **deny** | 파일에서 멈춤 |
| `deny` | `auto_run` | **허용** ⚠️ | 파일에서 멈춤 — 아래 함정 1 |
| `deny` | 없음 | **deny** | 상속 |
| `deny` | 있으나 **조건 불일치** | **deny** ⚠️ | 아래 함정 2 |
| `deny+hide` (폴더 자신) | 없음 | 폴더는 보이고 **자식이 사라짐** ⚠️ | 아래 함정 3 |

## 함정 4가지

### 함정 1 — 자식의 `auto_run` 한 줄이 부모의 `deny`를 무효화한다

위험도가 노드 간에는 쓰이지 않으므로, **위험도 1짜리 `auto_run`이 위험도 3짜리 부모 `deny`를
이긴다.** `FUSE_정책_로직_검증.md` **F-5**, `액션_설계_검토.md` 2.2에 상세히 있다.

`docs/PolicyPriorityDesign.md` 규칙 4가 "auto_run을 걸어놓고 조상 deny에 막히는 자기모순을 피한다"며
**의도한 동작으로 명시**했으므로 버그는 아니다. 다만 `auto_run`이라는 이름만으로는
차단 해제 효과를 예상할 수 없어, **정책 편집 권한이 있으면 누구나 한 줄로 상위 차단을 우회**할 수 있다.

### 함정 2 — "조건 불일치"와 "정책 없음"이 똑같이 취급된다

`policy_eval_line()`은 조건이 안 맞으면 `POLICY_ALLOW`(0)를 돌려준다(`policy_eval.c:222`).
`resolve_policy`는 0을 "이 노드엔 아무것도 없음"으로 보고 **계속 위로 올라간다.**

```
/기밀/            deny  (조건: 항상)
/기밀/보고서.pdf  show  (조건: 9~18시)

19시에 접근  →  파일의 show 는 조건 불일치 → 0 → 부모로 올라감 → deny 적용 → 막힘
```

**"파일에 정책을 걸었으니 폴더 건 무시된다"는 틀렸다.** 조건이 지금 맞을 때만 무시된다.

### 함정 3 — 폴더의 `hide`는 자기 자신에게 적용되지 않는다

`caf_readdir` `:829-832`

```c
bool hide_from_listing = (status == POLICY_HIDE || status == POLICY_DENY_HIDE)
                          && !(is_directory && matched_at_self);
```

- 폴더 B가 **자기 자신**에게 `deny+hide` → B는 부모 목록에 **그대로 보인다**
- B 안의 **정책 없는 자식들**이 B의 hide를 상속 → **사라진다**
- 폴더 B 자체를 숨기고 싶으면 → **B의 부모**에 hide를 건다

부수 효과: 중간에 정책 없는 폴더가 끼면 그 폴더가 조상의 hide를 물려받아 사라지고,
그 밑의 `show`는 **도달 불가능**해진다 — 목록에서만이 아니라 **전체 경로를 직접 열어도 막힌다**(2026-08-26 확인. 숨은 폴더의 `getattr` 이 `-ENOENT`). 자세한 것은 `docs/PolicyPriorityDesign.md` "도달 가능성 주의사항".

### 함정 4 — `auto_run`은 상속되지 않는다 (FUSE와 external_app의 모델이 다르다)

| | 조상 정책을 보는가 |
|---|---|
| FUSE (`resolve_policy`) | ✅ 루트까지 올라간다 |
| `external_app.py` (`_scan_single_file` `:82`) | ❌ **대상 자신의 xattr만 본다** |

즉 **폴더에 `auto_run`을 걸어도 그 안의 파일들은 자동 실행되지 않는다.** 폴더 자신만
`xdg-open <폴더>`로 열린다(파일 관리자가 뜬다). 파일마다 각각 걸어야 한다.

## 웹 UI가 실제와 어긋나는 두 곳

| 항목 | 실제(FUSE) | 웹 UI |
|---|---|---|
| 조상 탐색 범위 | 마운트 루트까지 | 스캔한 폴더까지만 (`annotate_priority_preview`) |
| 정책 목록 조회 | — | `/api/policies`가 `os.listdir` 비재귀 → **조상 정책이 화면에 안 보임** (`REMAINING_WORK.md` D-1) |

→ **시연용 폴더 구조는 얕게 유지할 것.** 깊게 중첩하면 "UI엔 안 보이는 조상 정책 때문에 막힌다".

---

# 3번 — 정책 규칙은 정리되어 있는가

## 결론

**개발자용 설계·검증 문서는 충분히 있다. 사용자가 볼 한 장짜리 규칙 요약이 없다.**

## 어디에 무엇이 있는가

| 문서 | 담당 | 신뢰도 |
|---|---|---|
| `docs/PolicyPriorityDesign.md` | 상속·우선순위 규칙 1~5, 폴더 hide, auto_run 2단 구조, 엣지 케이스 | ⭐ **가장 정확.** 코드가 이대로 구현돼 있음 (`REMAINING_WORK.md` F절에서 확인) |
| `CLAUDE.md` "정책 포맷" 절 | 9/10필드, 조건 필드 의미, 하위호환, 파서 3곳 위치 | ⭐ 최신 |
| `Doc/claude/인터페이스_명세서.md` 5절 | 포맷 명세 | ✅ 2026-08-09 갱신 완료 |
| `Doc/claude/액션_설계_검토.md` | 액션 4종 + 옵션 2종의 충분성·중복·누락, 확장 아이디어 | ✅ |
| `Doc/claude/FUSE_정책_로직_검증.md` | 결함 F-1 ~ F-12 (심각도별) | ✅ |
| `Doc/claude/문맥_설계_검토.md` | 조건(문맥) 축 검토 | ✅ |
| `docs/FUSE_CHECKLIST_COMPLETION.md` | 구현 체크리스트 | ✅ |

## 빠져 있는 것

### (1) 사용자용 요약이 없다 🟠

위 문서는 전부 **"왜 이렇게 만들었나 / 어디가 잘못됐나"** 를 다룬다. **"정책을 어떻게 쓰면
되나"** 를 한 장으로 정리한 문서가 없다. 팀원이 정책을 만들려면 지금은 4개 문서를 읽어야 한다.

필요한 내용은 이 정도다.

```
1. 정책 한 줄의 형식          9/10필드, X = 제약 없음, 전부 AND
2. 액션 4개 + 옵션 2개        deny / read_only / show / auto_run
3. 노드 간 규칙               가까운 쪽이 이긴다 (2번 답변 축 A)
4. 노드 내 규칙               위험도가 높은 쪽이 이긴다 (축 B)
5. 함정 4가지                 2번 답변의 함정 1~4
6. 자주 쓰는 예제 5~6개       시간 / WiFi / USB / 프로세스 / 복합
```

### (2) 코드와 문서가 아직 어긋나는 항목 🟠

| 항목 | 내용 | 출처 |
|---|---|---|
| legacy `hide` 액션 | 위험도 4점이라 `read_only`(2점)를 이겨 **"숨겨졌지만 자유롭게 쓸 수 있는 파일"** 이 된다. 문서에는 "hide는 deny의 옵션"이라고 적혀 있어 실제와 다름 | `액션_설계_검토.md` 2.1, `FUSE_정책_로직_검증.md` F-4 (2026-09-23 🔒 — 웹 UI·API·CLI 로는 안 생긴다. 백킹 직접 `setfattr` 만) |
| CLI 설정기 | 11필드 생성 + `auto_close`를 독립 액션 취급 → WEB/API의 9/10필드와 불일치 | `REMAINING_WORK.md` D-2 |
| 정책 크기 상한 | **어느 문서에도 안 적혀 있다** (7번 질문 관련, F-2) | — |

### 권장

위 문서에서 **확정된 규칙만** 뽑아 `Doc/정책_규칙.md` 한 장으로 만드는 것. 필요하면 별도로 요청.
설계 논의(왜 이렇게 했는가)는 기존 문서에 남기고, 요약본은 "무엇을 쓸 수 있는가"만 담는다.

---

# 4번 — auto_close가 실제로 잘 종료되는지 확인됐는가

> 질문의 "문맥 만족 시 종료"는 **문맥 이탈 시**의 오기로 읽었다.

## 결론

**아니다. 실환경 검증이 안 됐다. 자동 테스트는 전부 모킹이라 실제 앱을 닫는지 알 수 없다.**

## 코드상 경로는 있다

`context_monitor_thread()` `:416-420`

```python
elif not is_active_context and registry_key in registry_obj.triggered:
    if policy.get("auto_close"):
        close_auto_run_process(registry_obj, registry_key)
    registry_obj.triggered.remove(registry_key)
```

## 테스트가 검증하는 것 / 안 하는 것

`tests/test_external_app.py`

| 테스트 | 검증 대상 |
|---|---|
| `test_close_prefers_tracked_window_without_pkill` | window_id가 있으면 pkill을 안 부른다 (**호출 여부만**) |
| `test_close_falls_back_to_pkill_without_wmctrl` | wmctrl이 없으면 pkill로 간다 |
| `test_close_kills_process_if_terminate_times_out` | terminate 타임아웃 시 kill 호출 |
| `test_open_session_tracks_new_window` | 창 목록 diff 로직 |

전부 `unittest.mock.patch`로 `shutil.which` / `subprocess`를 갈아끼운다.
**실제 LibreOffice 창이 닫히는지는 하나도 확인하지 않는다.**

`REMAINING_WORK.md` B의 열린 체크박스가 그대로다.

```
[ ] auto_close 가 LibreOffice / Evince / Gedit 같은 실제 앱의 창을 닫는가
```

## 실환경에서 실패할 요인 (확률 순)

| 요인 | 내용 |
|---|---|
| 🔴 **Wayland** | `wmctrl`은 X11 전용. Wayland 세션이면 1단계가 통째로 무력화 → 항상 pkill 폴백. **`echo $XDG_SESSION_TYPE`으로 먼저 확인할 것** |
| 🔴 **창 특정 실패** | 1번 답변의 (1)(2). 같은 파일을 이미 열어두면 window_id를 못 잡는다 |
| 🟠 **`terminate()`가 무의미** | `process`는 이미 종료된 `xdg-open`이다. `poll()`이 None이 아니므로 아무것도 안 한다 |
| 🟠 **`pkill -f` 과잉 살상** | 무관한 프로세스까지 죽인다 (`REMAINING_WORK.md` B-1) |
| 🟡 **최대 10초 지연** | `time.sleep(10)` `:422`. 문맥을 벗어나도 최대 10초는 열려 있다 |
| 🟡 **재시작하면 추적 소실** | `triggered` / `processes`는 메모리에만 있다. `external_app.py`를 재시작하면 이미 열린 A'는 **영원히 닫히지 않는다** |
| 🟡 **wmctrl 미설치** | `SETUP.sh`가 설치하지만 시연 PC에서 재확인 필요 |

## 리허설 체크 절차 (제안)

```
1. echo $XDG_SESSION_TYPE      → x11 이어야 한다. wayland 면 로그인 화면에서 X11 선택
2. which wmctrl                → 경로가 나와야 한다
3. 대상 파일을 미리 열지 않은 상태에서 문맥 진입 → 열리는지
4. wmctrl -lpx                 → 그 창이 목록에 있는지, id 확인
5. 문맥 이탈 → 10초 이내에 그 창만 닫히는지
6. 무관한 창(터미널, 브라우저)이 같이 죽지 않는지  ← 가장 중요
```

---

# 5번 — auto_close 미설정 + 이탈 후 재진입

## 결론

**다시 연다. 프로그램이 2개가 될 수 있다. 설계 의도는 맞지만, `auto_close=false`와의 조합은 위험하다.**

## 왜 다시 열리는가

`context_monitor_thread()` `:416-419`

```python
elif not is_active_context and registry_key in registry_obj.triggered:
    if policy.get("auto_close"):
        close_auto_run_process(registry_obj, registry_key)   # ← auto_close 일 때만
    registry_obj.triggered.remove(registry_key)              # ← 항상 실행된다
```

`triggered`에서 빼는 것은 **`auto_close` 여부와 무관하게 항상** 일어난다. 그래서:

```
문맥 진입    triggered 에 없음  → xdg-open  → triggered 에 추가       [C 실행]
문맥 이탈    auto_close=false  → 닫지 않음 → triggered 에서 제거     [C 살아있음]
문맥 재진입  triggered 에 없음  → xdg-open  다시 발사                 [C' 실행]
                                              └ C 는 아직 살아 있다
```

## 실제로 창이 2개가 되는가 — 앱에 따라 다르다

`xdg-open`이 2번 발사되는 것은 확실하다. 결과는 앱이 결정한다.

| 앱 | 결과 |
|---|---|
| LibreOffice / Evince / gedit (단일 인스턴스) | 기존 창을 **포커스만** 한다 → 창이 갑자기 앞으로 튀어나옴 |
| eog, VLC, 브라우저 | **새 창 / 새 탭**이 생기는 경우가 있다 |
| 폴더 대상 auto_run (Nautilus) | 기존 창 재사용 |

즉 "파일 2개가 열린다"기보다 **"열려 있는 창이 문맥 재진입마다 방해하듯 튀어나온다"** 가
더 흔한 증상이다.

## 의도한 것인가 — 그렇다

`REMAINING_WORK.md` B의 검증 항목에 **명시돼 있다.**

```
[ ] 같은 활성 구간에서 중복 실행되지 않고, 이탈 후 재진입하면 다시 열리는가
```

"재진입 시 다시 연다"가 원하는 동작이다. `triggered` set은 **한 활성 구간 안에서의 중복만**
막는 장치이지, 영구 1회 실행 플래그가 아니다.

## 괜찮은가 — `auto_close=false` 조합에서는 안 괜찮다

### 이유 1 — 의미가 모순된다

`auto_close=false`를 선택했다는 것은 **"이탈해도 사용자가 계속 쓰게 두겠다"** 는 뜻이다.
그런데 재진입 시 또 여는 것은 그 선택과 어긋난다.

- 사용자가 **닫아버린** 파일 → 재진입 때 마음대로 다시 열린다
- 사용자가 **계속 쓰던** 파일 → 중복 실행 / 창 포커스 강탈

### 이유 2 — 문맥 경계에서 진동한다 🔴 이게 실질적 위험

`policy_matches_context()`는 **매 10초마다** 순간 판정만 한다. 히스테리시스가 없다.

```
WiFi 스캔 결과에서 대상 BSSID 가 들락날락 (신호 약할 때 흔함)
BT RSSI 가 임계 근처에서 흔들림
프로세스가 잠깐 종료됐다 재시작

  →  10초마다  이탈 → 재진입 → 이탈 → 재진입 …
  →  10초마다  창이 계속 튀어나온다
```

시간 조건은 정각에 한 번만 넘어가므로 안전하지만, **WiFi/BT/프로세스 조건은 진동이 정상이다.**
시연 중 이게 터지면 화면이 계속 방해받는다.

## 선택지

| 안 | 내용 | 평가 |
|---|---|---|
| (a) 현행 유지 | 재진입마다 재실행 | 위 문제 그대로 |
| (b) `auto_close=false`면 재실행 안 함 | 이탈해도 `triggered`를 안 지운다 → **영구 1회** | ❌ 재진입 데모가 죽는다 |
| (c) 살아 있으면 건너뛴다 | `track_window`를 **항상** 켜서 창/프로세스가 살아 있으면 실행 skip | ✅ 변경 작음 |
| (d) 히스테리시스 | 연속 N회(예: 2~3회) 불일치일 때만 이탈로 인정 | ✅ 변경 가장 작음 |

**권장: (d)를 먼저, 여유 있으면 (c)를 추가.**

(d)만으로 진동 문제(이유 2)가 해결된다. 카운터 하나면 된다.

```python
# ContextRegistry 에 miss_count = {} 추가
MISS_THRESHOLD = 2      # 연속 2회(=20초) 불일치해야 이탈로 인정

if is_active_context:
    registry_obj.miss_count[registry_key] = 0
    if registry_key not in registry_obj.triggered:
        ...  # 기존 실행 로직
else:
    misses = registry_obj.miss_count.get(registry_key, 0) + 1
    registry_obj.miss_count[registry_key] = misses
    if misses >= MISS_THRESHOLD and registry_key in registry_obj.triggered:
        ...  # 기존 이탈 로직
```

(c)의 비용: `find_opened_window()`가 창을 못 찾으면 **4초를 기다린다**(`:206` 타임아웃).
`track_window`를 항상 켜면 auto_run 대상이 많을 때 감시 스레드가 그만큼 느려진다.
대상이 5개를 넘으면 타임아웃을 1~2초로 줄이는 편이 낫다.

> 참고: `legacy_context_monitor_thread()` `:378`에는 `triggered`를 `registry_key`가 아니라
> `file_path`로 지우는 버그가 있다(`:380-381`). 호출되지 않는 죽은 코드이지만
> (`REMAINING_WORK.md` D-3), 실수로 되살리면 이탈 처리가 아예 동작하지 않는다. **삭제 권장.**

---

# 6번 — 이동·복제 시 정책도 같이 복사되는가

## 결론

~~**`mv`(마운트 내부)는 따라간다. `cp`는 옵션 없이는 사라진다. 그리고 상속 정책은 이동으로 영구히 풀린다.**~~
(2026-09-20 09:52 — `cp` 도 따라간다. 2026-08-26 `copy_hint` 승계가 들어왔고 실측으로 확인됐다. 상속이 이동으로 풀리는 것만 그대로다)

## 작업별 결과표

| 작업 | 정책 | 이유 |
|---|---|---|
| 마운트 안 → 안, `mv` | ✅ **따라간다** | `caf_rename` → `rename(2)`. 같은 inode를 그대로 옮기므로 xattr이 붙어 있다 |
| 마운트 안 → 안, `cp` (옵션 없음) | ~~❌ **사라진다**~~ ✅ **따라붙는다** | ~~`caf_create`로 새 inode. `cp`가 xattr을 읽지 않는다~~ (2026-09-20 09:52 — `copy_hint` 가 원본 정책을 사본에 붙인다. 로그 `[POLICY_COPY] path=…`, `E25` ✅) |
| 마운트 안 → 안, `cp --preserve=xattr` | ~~❌ **안 따라간다**~~ ✅ **따라붙는다** | 2026-08-26 실측. `caf_setxattr` 이 `user.cafs.policy` 를 이름만 보고 `-EACCES` 로 막는다(F-1 정책 검사) — `cp` 는 경고만 내고 파일은 만든다. ~~**정책을 옮기려면 백업 경로에서 하거나 웹 UI 로 다시 건다**~~ (2026-09-20 09:52 — `setxattr` 은 여전히 막히지만 `copy_hint` 가 대신 붙여 결과는 승계다) |
| 마운트 안 → 안, `cp -a` / `cp -p` | ⚠️ **실패한다** | `-a`/`-p`는 preserve를 강제 → `.chown`/`.utimens` 미구현으로 **하드 에러** (9번 답변) |
| 마운트 → 마운트 밖 (같은 디스크라도) | ❌ **사라진다** | `mv`도 파일시스템 경계를 넘으면 copy + unlink가 된다 → `cp`와 동일 |
| 마운트 → USB / 다른 디스크 | ❌ **사라진다** | 위 + 대상 FS가 xattr을 지원해야 함 (아래 별도 절) |
| Nautilus 드래그 복사 | ~~❌ **대개 사라진다**~~ ✅ **따라붙는다** | ~~GIO 기본 복사는 `user.*` xattr을 옮기지 않는다~~ (2026-09-20 09:52 — 붙여넣기도 `copy_hint` 경로라 붙는다. 공백 있는 파일명도 확인됨) |
| `rsync -a` | ❌ | `-X`(`--xattrs`)를 붙여야 한다 |
| `tar` | ❌ | `--xattrs --xattrs-include='user.*'` 필요 |
| zip / 메일 첨부 / 웹 업로드 | ❌ | 내용만 전송한다 |

## 정말 중요한 문제 2가지

### (1) 상속 정책은 이동 한 번으로 영구히 풀린다 🔴

정책은 **파일 자신의 xattr**에만 붙어 있다. 부모 폴더 정책은 "상속"이라는 이름이지만 실제로는
`resolve_policy`가 **매번 경로를 거슬러 올라가 다시 찾는 것**이다. 즉 파일에 아무것도 안 붙어 있다.

```
/기밀/            deny  (조건: 회사 WiFi 아닐 때)
/기밀/문서.pdf    정책 없음  →  회사 밖에서는 상속으로 막힘

회사 안(조건 불일치, 상속 deny 발동 안 함)에서
  mv /기밀/문서.pdf /공용/문서.pdf     ← 정상 허용된다

이후 회사 밖에 나가도  /공용/문서.pdf 는 이제 아무 정책도 못 받는다 → 영구히 자유
```

`caf_rename`은 `check_modification_policy("rename_from", from)`으로 **상속까지 포함해** 검사하므로
(`:1009`), **지금 조건이 맞으면** 이동이 막힌다. 문제는 **조건이 안 맞는 시간대에는 이동이 허용된다**는 점이다.
상속 기반 보호는 "조건이 안 맞는 순간"에 이동 한 번으로 풀린다.

→ 중요한 파일은 **폴더 상속에 의존하지 말고 파일 자신에게 직접 정책을 걸 것.**

### (2) 마운트를 통해 정책 자체를 지울 수 있다 ✅ (F-1) — 해결됨

> **2026-08-25 확인 — 막혔다.** `caf_setxattr`(`:1549`)/`caf_removexattr`(`:1637`) 이
> `user.cafs.policy` 를 문맥과 무관하게 `-EACCES` 로 거부한다. 위 `setfattr -x` 는 이제 실패한다.
> **남은 일은 e2e `07` 케이스 6 의 `qa_known_fail` 래퍼를 벗기는 것뿐이다.**
>
> 아래는 수정 전 기록.

`caf_setxattr`(`:1351`) / `caf_removexattr`(`:1430`)에 **정책 검사가 전혀 없다.**

```bash
setfattr -x user.cafs.policy /tmp/fuse_mount/기밀문서.pdf   # deny 가 걸려 있어도 통과한다
```

"복사할 때 정책이 유지되는가"를 논하기 전에, **정책을 지우는 것 자체가 자유롭다.**
`FUSE_정책_로직_검증.md` F-1. 수정은 `check_modification_policy()` 호출 2줄 추가 수준이다.

## 권장 조치 (비용 낮은 순)

| # | 조치 | 비용 |
|---|---|---|
| 1 | ~~`caf_setxattr`/`caf_removexattr`에 정책 검사 추가 (F-1)~~ **2026-08-25 해결됨** | — |
| 2 | `.chown`/`.utimens` 구현 (9번 답변 방법 A) → `cp -a`/`rsync -aX`가 정상 동작하게 됨 | 30분 |
| 3 | ~~웹 UI·문서에 명시: "복사는 정책을 옮기지 않습니다" — **2026-08-26 실측으로 확정.** 마운트 안에서는 `cp` 도 `cp --preserve=xattr` 도 정책을 못 옮긴다(후자는 `setxattr` 정책 검사에 막힘). 옮기려면 백업 경로(`/tmp/fuse_root`)에서 복사하거나 정책을 다시 건다~~ (2026-09-20 09:52 — **반대로 적어야 한다.** 마운트 안 복사는 정책이 따라붙는다. 이 조치는 폐기) | 문서 |
| 4 | 중요한 파일은 폴더 상속에 의존하지 말고 파일 자신에게 직접 걸도록 시나리오 재구성 | 시나리오 |

---

# 추가 — USB / 다른 디스크로 옮기면 xattr이 사라지는 문제

## 왜 사라지는가 — 원인이 3중이다

### 원인 1 — 도구가 안 옮긴다 (해결 가능)
`cp`, Nautilus 드래그, `rsync -a` 모두 기본적으로 `user.*` xattr 을 무시한다. `--preserve=xattr` /
`-X` / `--xattrs` 를 붙이면 일반 파일시스템에서는 해결되지만, ~~**CAAFS 마운트 안에서는 안 된다** —
`caf_setxattr` 이 정책 xattr 쓰기를 막기 때문이다(2026-08-26 확인).~~
(2026-09-20 09:52 — 마운트 **안→안** 은 `copy_hint` 가 붙여 준다. 도구가 못 옮기는 문제는 마운트 **밖**으로 나갈 때만 남는다)

### 원인 2 — 대상 파일시스템이 지원하지 않는다 (해결 불가) 🔴

| 파일시스템 | `user.*` xattr | 비고 |
|---|---|---|
| ext4 / XFS / Btrfs | ✅ | |
| **FAT32 / exFAT** | ❌ | **USB 메모리의 기본 포맷.** 구조적으로 저장할 자리가 없다 |
| NTFS (ntfs-3g) | △ | 대체 데이터 스트림에 매핑되지만 마운트 옵션 의존. Windows에서 다루면 유실 |
| tmpfs | △ | 커널 6.6 미만 미지원 (`REMAINING_WORK.md` C-2) |
| SMB / NFS / 클라우드 동기화 | ❌ 대개 | |
| zip / 메일 / 웹 업로드 | ❌ | 애초에 내용만 전송 |

**USB 반출 시나리오는 대부분 여기서 끝난다.** 도구를 아무리 고쳐도 FAT32에는 못 쓴다.

### 원인 3 — 저장돼도 읽을 사람이 없다 (근본) 🔴

xattr이 살아남아도, 옮긴 PC에 CAAFS가 없으면 **아무도 그 값을 평가하지 않는다.**

```
정책 = 파일에 붙은 라벨
강제력 = FUSE 데몬

라벨만 따라가고 데몬이 없으면, 라벨은 그냥 무시되는 메타데이터다.
```

**원인 1과 2를 다 해결해도 원인 3이 남는다.**
그래서 "xattr을 따라가게 만들자"는 방향 자체가 근본 해결이 아니다.

## 대응 방식 후보 7가지

| 방식 | 내용 | 장점 | 단점 | 평가 |
|---|---|---|---|---|
| **A. 예방** | `device` 문맥으로 USB 연결 시 대상 폴더를 `deny` | **구현 0줄 — 이미 되는 기능.** 확실하게 막힌다 | USB만. 네트워크·메일은 못 막음. 와일드카드 없음(아래) | ⭐ **채택** |
| **B. 경고** | `caf_open`에서 요청 프로세스가 복사 도구면 팝업 | 질문이 요구한 "사라진다고 알리기" 그 자체. 팝업 인프라 이미 있음 | 이름만 바꾸면 우회. 보안 경계가 아니라 사고 방지 | ⭐ **채택** |
| **C. 기록** | 같은 지점에서 `fuse_log.txt`에 감사 로그 | 비용 최저, 실패 위험 0, 발표 소재 | 사후적. 막지 못한다 | ⭐ **채택** |
| D. 사이드카 | `x.pdf` 옆에 `x.pdf.caafs`로 정책 동반 | FAT32에서도 살아남음. 타 PC에서 복원 가능 | **사용자가 사이드카를 안 가져가면 끝.** 파일이 두 배로 보임(readdir 필터 추가 필요), 이름 변경·삭제 동기화 부담 | ❌ 비용 대비 효과 나쁨 |
| E. 파일 내부 삽입 | PDF XMP / EXIF / 오피스 속성에 정책 embed | 파일 하나만 옮겨도 따라감. FS 무관 | 형식마다 다른 라이브러리. txt·zip·바이너리 불가. **원본 변조**(해시 변함) | ❌ 범용 불가 |
| F. 반출 전용 포장 | `caafs-export` 헬퍼 — `tar --xattrs`나 암호화 컨테이너로 감싸 줌 | 정책이 확실히 따라감. Nautilus 확장(`caafs_refresh.py`)이 있어 우클릭 메뉴 추가 가능 | **사용자가 그 경로를 써야만 의미가 있다.** 그냥 드래그하면 무력 | 🟡 A와 짝으로 여유 있으면 |
| G. 중앙 정책 DB | 파일 해시 → 정책 매핑을 서버에 두고 조회 | xattr 유실과 무관. 타 PC의 CAAFS가 복원 | 서버 필요. **파일을 수정하면 해시가 바뀜.** 현 아키텍처(로컬 xattr 단일 진실)를 통째로 뒤집음 | ❌ 규모에 과함 |

## 무엇이 제일 나은가

### 먼저 인정해야 할 것

**"정책이 파일을 따라 어디든 간다"는 목표는 이 구조에서 달성 불가능하다.**
DRM 수준(전용 뷰어 + 암호화 + 키 서버)이 아니면 안 된다. 그러니 목표를 바꿔야 한다.

> **정책을 따라가게 만드는 것이 아니라,
> 정책의 유효 경계를 분명히 하고, 그 경계를 넘는 순간을 알리고 기록한다.**

### 권장 — A + B + C 3층

```
┌─ 1층  예방 ──────────────────────────────────────────────────┐
│  device 문맥으로 USB 반출 자체를 deny                          │
│  구현 0줄 — 지금 되는 기능                                     │
│  "막을 수 있는 것은 막는다"                                     │
└──────────────────────────────────────────────────────────────┘
              ↓ 뚫리면 (네트워크 업로드, 메일, 클라우드)
┌─ 2층  경고 ──────────────────────────────────────────────────┐
│  caf_open 에서 요청 프로세스가 복사 도구면 팝업                  │
│  반나절                                                        │
│  "못 막는 것은 사용자에게 알린다"                                │
└──────────────────────────────────────────────────────────────┘
              ↓ 무시하면
┌─ 3층  기록 ──────────────────────────────────────────────────┐
│  fuse_log.txt 에 언제·누가·어떤 도구로 읽었는지 감사 로그        │
│  1시간                                                         │
│  "알려도 나가면 흔적을 남긴다"                                   │
└──────────────────────────────────────────────────────────────┘
```

**이 조합인 이유**

- 세 층 모두 **기존 인프라만 쓴다.** 새 감지기·서버·형식별 처리가 없다
- 층끼리 서로를 대체한다. 1층이 과하면 2층만 켜고, 2층이 우회되면 3층이 남는다
- 발표에서 정직하게 설명된다: **"막을 수 있는 건 막고, 못 막는 건 알리고, 알려도 나가면 남긴다.
  파일시스템 계층에서 완전한 차단은 원리적으로 불가능하다."**

### 하나만 고른다면 → **2층 (경고)**

- 질문이 정확히 요구한 것이다 ("사라진다고 알리기")
- **실제 사고의 대부분은 악의가 아니라 "정책이 사라지는 줄 모르고" 반출하는 경우**다
- 팝업 인프라(`external_app.py`의 `show_popup()` `:454`, `notify_external()` `:235`)가
  이미 동작 중이라 반나절이면 된다

---

## 1층 구현 — 지금 되는 것

`dev_detector`가 USB를 `device:<subsystem>:<model>:<serial>:<name>` 형식으로 이미 문맥에 넣는다.

```
r_usb|X|X|X|X|X|X|device:block:SanDisk_Ultra:4C530001:sdb1|deny|true
```

**단, 제약이 하나 있다 — 와일드카드가 없다.** `policy_eval.c`의 `value_in_csv()`(`:29`)가
`strcmp`로 완전 일치만 본다. 즉 **"아무 USB나 꽂히면"** 을 표현할 수 없고, 알려진 USB를
하나씩 등록해야 한다.

시연에서는 데모용 USB 하나만 등록하면 충분하지만, 일반화하려면 접두어 매칭을 넣어야 한다
(`policy_eval.c` 10줄 수준).

```c
/* value_in_csv 안, strcmp 비교 자리에 추가 */
char *token_trimmed = trim_spaces(token);
size_t token_len = strlen(token_trimmed);

/* 끝이 '*' 이면 접두어 매칭 — 예: device:block:* */
if (token_len > 0 && token_trimmed[token_len - 1] == '*') {
    if (strncmp(token_trimmed, value, token_len - 1) == 0) {
        return 1;
    }
} else if (strcmp(token_trimmed, value) == 0) {
    return 1;
}
```

> 이 변경은 `policy_eval.c` 하나만 고치면 되지만, **파서가 3곳**이므로
> `api_server.py`의 `_values_match()`와 `external_app.py`의 `_matches_any()`도 같이 고쳐야
> 미리보기·auto_run 판정이 어긋나지 않는다 (CLAUDE.md "정책 포맷" 절).

## 2층 + 3층 구현 스케치

### 요청 프로세스 식별

**현재 코드에 `fuse_get_context()` 사용처가 0곳이다.** 새로 넣어야 한다.

```c
/*
 * 이 FUSE 요청을 보낸 프로세스의 실행 파일 이름을 얻는다.
 * fuse_get_context() 는 콜백 안에서만 유효하다.
 */
static void get_caller_comm(char *out, size_t size)
{
    struct fuse_context *ctx = fuse_get_context();

    char proc_path[64];
    snprintf(proc_path, sizeof(proc_path), "/proc/%d/comm", ctx->pid);

    out[0] = '\0';

    FILE *fp = fopen(proc_path, "r");
    if (fp == NULL) {
        return;
    }

    if (fgets(out, (int)size, fp) != NULL) {
        char *newline = strchr(out, '\n');
        if (newline != NULL) {
            *newline = '\0';
        }
    }

    fclose(fp);
}

/* 알려진 복사·반출 도구인가 */
static int is_export_tool(const char *comm)
{
    /*
     * nautilus 는 넣지 않는다 — 썸네일 생성으로도 open 하므로 오탐이 심하다.
     * 실제로 파일을 통째로 읽어 내보내는 도구만 넣는다.
     */
    static const char *tools[] = {
        "cp", "mv", "rsync", "scp", "sftp",
        "tar", "zip", "gio", "gvfsd-copy", NULL
    };

    for (int i = 0; tools[i] != NULL; i++) {
        if (strcmp(comm, tools[i]) == 0) {
            return 1;
        }
    }
    return 0;
}
```

### `caf_open` 안, 정책 판정 직후에 삽입

```c
char caller[64];
get_caller_comm(caller, sizeof(caller));

if (is_export_tool(caller)) {
    /* 3층 — 감사 로그 */
    write_log("[EXPORT] path=%s tool=%s pid=%d uid=%d status=%d "
              "msg=xattr 정책은 복사본에 따라가지 않음",
              path,
              caller,
              fuse_get_context()->pid,
              fuse_get_context()->uid,
              status);

    /* 2층 — 데스크톱 팝업 */
    notify_external("EXPORT_WARN", path);
}
```

`external_app.py`의 `show_popup()` `:459`에서 opcode를 허용 목록에 넣고 문구를 분기한다.

```python
valid_actions = ["DENY", "hide", "read_only", "EXPORT_WARN"]
```

### 왜 `read`가 아니라 `open`인가

| | `caf_read`에 넣을 때 | `caf_open`에 넣을 때 |
|---|---|---|
| F-6 (read에 정책 검사 없음) | 선행 수정 필요 | **무관** |
| 페이지 캐시 (전제 3) | 두 번째 읽기부터 데몬에 안 온다 → 놓침 | **무관 — 복사는 반드시 open을 거친다** |
| 호출 빈도 | 파일 하나에 수백 번 → 팝업 폭탄 | 파일당 1회 |
| 단일 스레드(`-s`) 영향 | — | `notify_external`은 `sendto` 논블로킹 → **없음** |

**`open`에 넣으면 `액션_설계_검토.md`의 전제 1·2·3을 모두 피해 간다.** 이것이 이 방식이
반나절로 끝나는 이유다.

### 문구를 정직하게 쓸 것 ⚠️

FUSE는 **"어디로 복사되는지 모른다."** `read` 요청만 볼 뿐 목적지를 알 수 없다.
"USB로 나갑니다"라고 쓰면 거짓말이 된다.

```
❌ "이 파일이 USB로 복사되고 있습니다"
✅ "복사 도구(cp)가 이 파일을 읽고 있습니다.
    CAAFS 정책은 복사본에 따라가지 않습니다."
```

다만 `dev_detector`가 USB 연결 여부는 알고 있으므로, **"USB 연결 중 + 복사 도구"** 조합일 때만
경고 수위를 높이는 정도는 가능하다(공유 메모리에서 `Devices.count`를 보면 된다).

## 이 대응의 한계 — 발표 대비

| 예상 질문 | 답 |
|---|---|
| "`cp`를 `mycp`로 이름만 바꾸면 우회되지 않나요" | 맞다. **이건 보안 경계가 아니라 사고 방지 장치다.** 의도적 공격이 아니라 실수와 무심코 하는 반출을 줄이는 것이 목표다 (`액션_설계_검토.md` 6.0 전제 4와 같은 입장) |
| "복사를 완전히 막을 수는 없나요" | 없다. `read`는 열람이든 복사든 동일한 시스템 콜이다. `cat > 사본`, 스크립트, `mmap`, 스크린샷까지 막을 방법이 없다 |
| "그럼 왜 만드나요" | 3층 구조로 답한다 — 막을 수 있는 건 막고(USB deny), 못 막는 건 알리고(팝업), 알려도 나가면 남긴다(감사 로그) |
| "정책이 사라진 파일은 어떻게 되나요" | 평범한 파일이 된다. **정책의 유효 경계는 CAAFS 마운트 안이다.** 이 경계를 명시하는 것이 설계의 일부다 |

## 우선순위 정리

| 순위 | 항목 | 비용 | 비고 |
|---|---|---|---|
| 1 | ~~**F-1 수정** — `setxattr`/`removexattr`에 정책 검사~~ | **해결** | 2026-08-25 확인. 마운트에서는 정책을 못 지운다 |
| 2 | **2층 경고 + 3층 로그** | 반나절 | 전제 조건 없음. 질문이 요구한 것 |
| 3 | **1층 예방** — USB deny 정책 시나리오 작성 | 30분 | 코드 변경 0. 시나리오만 |
| 4 | `device` 조건 접두어 매칭(`*`) | 1시간 | 파서 3곳 동시 수정 |
| 5 | `.chown`/`.utimens` 구현 (9번 답변) | 30분 | `rsync -aX` 정상화 → "정책까지 옮기려면 `-X`"를 안내할 수 있게 됨 |
| 6 | F(반출 전용 포장) `caafs-export` | 1일 | 여유 있을 때 |

---

# 검증 한계

- **정적 코드 분석만 수행했다.** `make test`나 실제 마운트 검증은 하지 않았다
  (프로젝트 실행 명령은 사용자가 직접 실행하는 규칙).
- 1·4·5번의 "실패한다 / 미검증"은 **코드 경로상 그렇게 된다**는 뜻이며, 실제 앱·창 동작은
  Ubuntu 리허설에서 확인해야 한다.
- 파일시스템별 xattr 지원표는 일반적으로 알려진 내용이며, 시연 PC의 커널·마운트 옵션에서
  재확인이 필요하다. 특히 **NTFS(ntfs-3g)와 tmpfs는 환경에 따라 갈린다.**
- 제안한 코드 스케치는 방향을 보이기 위한 것으로, 그대로 붙여 넣어 컴파일되는 형태가 아니다.
  실제 적용 시에는 CLAUDE.md 규칙 13에 따라 파일별로 확인을 받아야 한다.

