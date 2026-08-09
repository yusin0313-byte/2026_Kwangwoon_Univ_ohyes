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

