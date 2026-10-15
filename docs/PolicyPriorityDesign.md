# 정책 상속/우선순위 처리 설계 (FUSE 구현용)

이 문서는 **폴더 단위 정책 상속**과 **정책 우선순위 판정**을 `src/fuse_passthrough.c`에
실제로 구현하기 위한 설계입니다. 실제 접근 차단/허용은 FUSE가 파일 연산을 가로채는
유일한 지점이므로 여기서 판정해야 하고, 웹 정책 설정기(`src/backend/api_server.py`)는
이 로직을 미리 계산해서 화면에 보여주는 **미리보기**만 제공합니다 (아래 "웹 UI 미리보기와의
관계" 참고). 이 문서는 그 실제 판정 로직을 담당자가 `fuse_passthrough.c`에 옮길 때
참고할 설계입니다.

## 배경

- 정책은 파일/폴더의 `user.cafs.policy` xattr에
  `rule_id|start|end|wifi|bt|process|network|device|action[|option][|weekdays]|mode:match|mismatch`
  형식으로 저장됩니다 (필드 수 4/6/7/8/9/10/11 가변 + `mode:` 접미어, 하위호환).
  (2026-09-13 확인 — `weekdays`와 `mode:`가 들어와 있습니다. **이 문서의 상속·우선순위
  규칙은 영향을 받지 않습니다** — 아래 "범위" 참조. 필드 표의 정본은 `CLAUDE.md`입니다.)
- 지금 `evaluate_policy()` ([fuse_passthrough.c:421](../src/fuse_passthrough.c:421))는
  **대상 경로 자기 자신의 xattr만** 봅니다. 조상 폴더로 올라가지 않고, 여러 줄이 동시에
  매치되면 **파일에 적힌 순서상 첫 매치**를 그대로 리턴합니다.
- 웹 UI에서 이제 폴더에도 정책을 걸 수 있게 됐지만, FUSE가 폴더 xattr을 전혀 안 보기
  때문에 실제로는 아무 효과가 없습니다. 이 문서가 그 간극을 메우는 설계입니다.
- **정책 문자열의 필드 분해(part_count 분기) 자체는 이 문서의 범위가 아닙니다** — 그건
  별도로 관리 중이며 건드리지 않습니다. 아래에서 `policy_eval_line`에 필요한 변경은
  액션 키워드 분기 끝에 두 줄 추가하는 것뿐입니다 (`show`, `auto_run`).

> **2026-09-06 확인 — 이 설계는 구현이 끝났다.** 아래 내용은 "앞으로 옮길 설계" 가 아니라
> **현재 `fuse_passthrough.c` 의 동작 설명**으로 읽으면 된다.
> 이후 추가된 것들(`connected_wifi:`/`connected_bt:` 조건, 분 단위 시간 `H:M`,
> 복사 시 정책 승계, UNO 자동 저장)은 **전부 조건 매칭·액션 집행 쪽이라 여기 적힌
> 상속·우선순위 규칙을 바꾸지 않는다.** 조건 문법과 필드 표의 정본은 `CLAUDE.md` 다.

## 우선순위 규칙 (정리)

1. **다른 노드끼리 (조상 vs 자손)**: 더 구체적인(가까운) 노드가 이긴다.
   대상 파일 자신 → 그 부모 폴더 → 조부모 폴더 → … → 마운트 루트 순으로 올라가면서,
   **조건에 맞는 정책 라인을 처음 찾은 노드에서 멈춘다.** 몇 단계든 끝까지 올라간다 —
   중간에 정책 없는 폴더가 여러 겹 껴 있어도 그냥 건너뛰듯 통과한다.
2. **같은 노드 안에서 여러 줄이 동시에 매치**: 작성 순서가 아니라 **위험도 순**으로 고른다.
   명시적 허용 예외인 `show` > `deny+hide` > `deny` > `read_only` > `auto_run` 순서로 선택한다.
3. **hide는 deny에 붙는 가시성 옵션이지만, 위험도에서는 hide 쪽이 이긴다.**
   (2026-08-25 확인 — 구현이 `DENY_HIDE`·`HIDE` 를 `DENY` 위에 둔다. 동급으로 두면
   **작성 순서로 결과가 갈리므로**(결함 F-3) 이 순위를 유지해야 한다.
   접근 차단 여부는 어느 쪽이든 같고, 갈리는 것은 목록에 보이느냐다)
4. **"자기 자신의 명시적 정책"의 범위를 `show`뿐 아니라 `auto_run`까지 넓힌다.**
   자기 자신에게 매치되는 `auto_run` 줄이 있으면, 그 자체로 "이 노드가 스스로 판단을
   내렸다"는 신호로 취급해서 조상 탐색을 멈춘다 — 그래야 auto_run으로 자동 실행을
   지시해놓고 정작 조상의 deny에 막혀서 안 열리는 자기모순이 안 생긴다. (단, 같은
   노드에 명시적 `deny`/`read_only`가 같이 있으면 규칙 2에 따라 그쪽이 여전히 이긴다.)
5. **폴더의 hide는 "자기 자신을 지우는 것"과 "자식들의 기본값"이 분리된다** — 자세한
   내용과 이유는 아래 "폴더의 hide 처리" 섹션 참고.

| 위험도 | action / hide 조합 |
|---|---|
| 5 (최고) | `show` (명시적 허용 예외) |
| 4 | `deny + hide`, legacy `hide` |
| 3 | `deny` (hide 없음) |
| 2 | `read_only` |
| 1 | `auto_run` |
| 0 (경쟁 제외) | 매치 안 됨 |

> 구현은 `fuse_passthrough.c:444` `policy_severity()` 다 (2026-08-25 확인 — 위 표와 일치).
> 아래 예시 코드의 `severity_rank()` 는 설계 당시의 초안이라 숫자가 다르다.

## 상태 코드 확장

기존 0/1/2/3/4 체계는 유지 (외부 ABI인 `notify_external`, readdir hide 체크 등이 이미
의존하고 있음). 여기에 두 개를 추가:

- **5 = SHOW_ALLOW** — 어떤 노드에서 `show` 줄이 매치돼서 명시적으로 "허용"으로 확정됐다는 뜻.
- **6 = AUTO_RUN_ALLOW** — 어떤 노드에서 `auto_run` 줄이 매치돼서 확정됐다는 뜻. FUSE
  접근 판정에서는 SHOW_ALLOW와 사실상 동일하게(허용, 탐색 중단) 취급되고, "실제로
  자동 실행을 트리거할지"는 여전히 external_app.py가 별도로 결정한다 (아래 "auto_run과
  접근 판정의 관계" 참고).

둘 다 0(이 노드엔 매치되는 줄이 없음, 계속 위로 올라가야 함)과 반드시 구분되어야 한다 —
안 그러면 깊은 곳의 `show`/`auto_run`이 얕은 곳의 `deny`를 못 이긴다.

```
0 = 매치 없음 (조상으로 계속 탐색)
2 = DENY_ACCESS
3 = READ_ONLY_MODE
4 = DENY_ACCESS_HIDE
5 = SHOW_ALLOW    (탐색 중단 + 허용 확정)
6 = AUTO_RUN_ALLOW (탐색 중단 + 허용 확정)
(1 = 명시적 hide)
```

### `policy_eval_line`에 필요한 추가 (두 줄)

지금 `action_str`이 "show"나 "auto_run"이면 어떤 strstr 분기에도 안 걸려서 그냥 0을
리턴합니다 — "조건 자체가 안 맞음"과 구분이 안 됩니다. if/else 체인 맨 끝에 두 줄만
추가하면 됩니다 (필드 분해 로직은 그대로):

```c
} else if (strstr(action_str, "show")) {
    strcpy(out_action, "SHOW_ALLOW");
    return 5;
} else if (strstr(action_str, "auto_run")) {
    strcpy(out_action, "AUTO_RUN_ALLOW");
    return 6;
}
```

## 단일 노드 평가: 첫 매치 → 최고 위험도 매치로 변경

기존 `evaluate_policy`(한 경로의 xattr을 파싱하던 함수)를 `evaluate_policy_node`로 바꾸고,
**첫 매치에서 리턴하지 않고 모든 줄을 훑어서 가장 위험도가 높은 매치를 채택**합니다.
같은 노드에 `deny`와 `auto_run`이 동시에 매치돼도, 아래 `severity_rank`로 고르면
`deny`가 자동으로 이깁니다 — 별도 특수 처리가 필요 없습니다.

```c
static int severity_rank(int status) {
    switch (status) {
        case 2: case 4: return 3; // deny, deny+hide 동급
        case 3: return 2;         // read_only
        case 5: case 6: return 1; // show, auto_run 동급
        default: return 0;        // 매치 없음
    }
}

static int evaluate_policy_node(const char *path, char *out_action) {
    char fullpath[PATH_MAX];
    make_fullpath(fullpath, path);

    char policy_buf[4096];
    ssize_t res = lgetxattr(fullpath, "user.cafs.policy", policy_buf, sizeof(policy_buf) - 1);
    if (res <= 0) return 0;
    policy_buf[res] = '\0';
    int current_hour = get_current_hour();

    int best_status = 0, best_rank = -1;
    char best_action[64] = {0};

    char *saveptr, *line = strtok_r(policy_buf, "\n", &saveptr);
    while (line != NULL) {
        line = trim_spaces(line);
        if (line[0] != '\0') {
            char local_action[64] = {0};
            int status = policy_eval_line(line, current_hour, shm_read(), local_action, sizeof(local_action));
            if (status != 0 && severity_rank(status) > best_rank) {
                best_rank = severity_rank(status);
                best_status = status;
                strcpy(best_action, local_action);
            }
        }
        line = strtok_r(NULL, "\n", &saveptr);
    }

    if (best_status != 0) strcpy(out_action, best_action);
    return best_status; // 0, 2, 3, 4, 5, 6 중 하나
}
```

## 조상 탐색: `resolve_policy`

폴더 자신의 hide 처리(아래 섹션)를 위해, 매치가 **"자기 자신에서" 일어났는지**
(`matched_at_self`)도 같이 리턴합니다.

```c
static int resolve_policy(const char *path, char *out_action, bool *matched_at_self) {
    char cur[PATH_MAX];
    snprintf(cur, sizeof(cur), "%s", path);
    if (matched_at_self) *matched_at_self = false;

    for (int depth = 0; depth < 1024; depth++) {
        int status = evaluate_policy_node(cur, out_action);
        if (status != 0) {
            if (matched_at_self) *matched_at_self = (depth == 0);
            return status; // 가장 가까운 매치, 탐색 중단
        }

        if (cur[0] == '/' && cur[1] == '\0') break; // 루트 도달, 종료

        char *slash = strrchr(cur, '/');
        if (slash == cur) { cur[0] = '/'; cur[1] = '\0'; } // "/a" -> "/"
        else *slash = '\0';                                 // "/a/b" -> "/a"
    }
    return 0; // 어디서도 안 걸림 -> 허용
}
```

- `cur`는 `path`의 복사본이라 원본을 변형하지 않음.
- 매 반복마다 문자열이 반드시 짧아져서 `"/"`에 도달 → 종료 보장 (`guard`/`depth`는 방어적
  안전장치일 뿐).
- 아직 존재하지 않는 경로(예: `mkdir`/`create` 대상)도 그냥 `lgetxattr` 실패 → 0 반환 →
  자연스럽게 부모로 올라가므로, "부모 경로만 따로 계산하는" 별도 헬퍼가 필요 없음.
- `matched_at_self`는 `caf_readdir`의 hide 판단에서만 쓰이고, `caf_open`/`caf_write`/
  `caf_mkdir` 등 나머지 콜백은 그냥 `NULL`을 넘겨서 무시하면 됨.

## 콜백별 적용 지점

| 콜백 | 대상 경로 | 처리 |
|---|---|---|
| `caf_opendir` | `path` | **hide 정책 검사 있음**(2026-08-24 확인) — `HIDE`/`DENY_HIDE` 이고 `matched_at_self` 가 아니면 `-ENOENT`. `deny`(hide 아님)는 통과한다 (아래 "폴더의 hide 처리" 참고) |
| `caf_readdir` (자식별) | `childpath` | 아래 "폴더의 hide 처리" 규칙대로 숨김 여부 결정 |
| `caf_open` | `path` | 2/3/4 → 기존 분기 로직 그대로, 함수 호출만 교체 |
| `caf_write` | `path` | 2/3/4 → 기존 분기 로직 그대로, 함수 호출만 교체 |
| `caf_mkdir` | `path` (새 디렉터리) | 2/3/4 → `-EACCES` |
| `caf_create` | `path` (새 파일) | 2/3/4 → `-EACCES` |
| `caf_unlink` | `path` (대상) | 2/3/4 → `-EACCES` |
| `caf_rmdir` | `path` (대상 디렉터리 자신) | 2/3/4 → `-EACCES` |
| `caf_rename` | `from`과 `to` 둘 다 | 둘 중 하나라도 2/3/4면 `-EACCES` |

> **2026-09-06 확인 — 실제 정책 검사는 위 표보다 넓다.** 이 표가 틀린 게 아니라
> 설계 당시 범위만 적힌 것이다. 지금 정책 검사가 걸린 콜백은 위에 더해
> `caf_read`·`caf_truncate`·`caf_chmod`·`caf_getattr`(hide 계열만 `-ENOENT`)·
> `caf_setxattr`/`caf_removexattr`·`caf_copy_file_range` 다. 이 중 셋은 성격이 다르므로
> **`CLAUDE.md` 의 "정책 검사가 걸린 콜백" 설명을 함께 볼 것** —
> `read` 는 열어 둔 파일도 문맥이 바뀌면 막고(`__thread` 1엔트리 캐시, 최대 0.2초 지연),
> `setxattr` 은 `user.cafs.policy` 에 한해 문맥과 무관하게 무조건 `-EACCES` 이며,
> `copy_file_range` 는 원본·사본 양쪽을 판정한 뒤 **원본의 정책을 사본에 승계**한다.

`mkdir`/`create`/`unlink`/`rmdir`/`rename`은 전부 `matched_at_self`를 무시하고 status만
본다 — 이건 "폴더 안을 들여다보는" 게 아니라 "특정 대상에 직접 뭘 하는" 연산이라
자기 자신 예외가 필요 없음.

`caf_mkdir` 예시:

```c
static int caf_mkdir(const char *path, mode_t mode) {
    char action[64] = {0};
    int status = resolve_policy(path, action, NULL);
    if (status == 2 || status == 3 || status == 4) return -EACCES;
    // ... 기존 mkdir 로직 그대로 ...
}
```

## 폴더의 hide 처리

### opendir은 절대 막지 않는다

초기 설계안은 `deny`(hide 여부 무관)면 `opendir` 자체를 차단했는데, 이러면 하위의
`show`/`auto_run`이 조상의 `deny`를 뚫는 예외 기능이 통째로 무의미해집니다 — 상위
폴더 문턱에서부터 막혀서 애초에 들어갈 수가 없으니까요. 그래서 **`opendir`은 정책
상태와 무관하게 항상 성공**합니다. 폴더의 `deny`가 실제로 하는 일은:

1. 그 폴더 **자신을 rename/삭제**(`caf_rmdir`/`caf_rename`)하는 걸 막는다.
2. **자기만의 정책이 없는 자식들의 기본값**이 된다 (`caf_readdir`의 자식별 평가가 이미
   자연스럽게 cascade시킴 — 별도 로직 불필요).

### hide는 "자기 자신"과 "자식 기본값"에서 다르게 작동한다

- **파일**: 자기 xattr에 hide가 있으면 자기 자신이 부모 목록에서 사라진다 (기존 동작
  그대로, 변경 없음).
- **폴더**: 자기 xattr의 hide는 **자기 자신을 부모 목록에서 지우는 데 쓰이지 않는다** —
  오직 "자기 안에 있는, 규칙 없는 자식들의 기본값"으로만 쓰인다. 즉 B가 자기 자신에게
  `deny+hide`를 걸어도 **B 자신은 항상 부모 목록에 그대로 보인다.**

`caf_readdir`에서 각 자식을 평가할 때 `matched_at_self`로 이걸 구분합니다:

```c
char action[64] = {0};
bool matched_at_self = false;
int status = resolve_policy(childpath, action, &matched_at_self);
bool is_directory = (de->d_type == DT_DIR);

// 폴더가 "자기 자신"의 hide로 매치된 경우엔 목록에서 안 지움 —
// 그건 자식들 기본값 용도지, 자기 자신을 숨기는 용도가 아님
bool hide_from_listing = (status == 1 || status == 4)
                          && !(is_directory && matched_at_self);
if (hide_from_listing) continue;
```

결과:
- B(폴더, 자기 자신에서 `deny+hide` 매치) → 예외 적용 → **부모 목록에서 안 지워짐**
- B 밑에서 규칙 없는 파일/폴더(조상인 B에서 매치, `matched_at_self=false`) → 예외 적용
  안 됨 → **지워짐** (자식이 폴더든 파일이든 동일)
- C(자기 자신에서 `show`/`auto_run` 매치, status 5/6) → 애초에 hide 상태가 아니므로 →
  **항상 보임**

이 규칙은 몇 단계를 중첩해도 재귀적으로 성립합니다 — 자기 자신에게 명시적 정책이
있는 폴더는 그 정책이 뭐든(hide가 있든 없든) 항상 자기 부모 목록에 보이고, 목록에서
사라지는 건 오직 "자기만의 정책이 없어서 조상 걸 물려받는" 경우뿐입니다.

폴더를 부모 목록에서 통째로 지우고 싶다면, `deny+hide`를 그 폴더가 아니라 **그 폴더의
부모**에 걸면 됩니다 — 그러면 그 폴더가 "규칙 없는 자식"이 되어 hide를 그대로
상속받아 자기 자신도 사라집니다.

### ⚠️ 도달 가능성(reachability) 주의사항

`show`/`auto_run`이 실제로 파일탐색기 탐색으로 도달 가능하려면, **그 대상까지 이어지는
경로의 모든 중간 폴더가 각자 자기 자신의 명시적 정책을 갖고 있어야 합니다.** 중간에
정책이 하나도 없는 폴더가 끼어 있으면, 그 폴더는 "규칙 없는 자식"으로 조상의 hide를
그대로 상속받아 **자기 자신이 숨어버리고**, 그 밑에 아무리 `show`/`auto_run`을 걸어놔도
탐색기로는 절대 도달할 수 없습니다.

예: `A ⊃ B ⊃ C ⊃ D`, B=`deny+hide`, C=정책 없음, D=`show`. B는 자기 정책이 있어서
A에 보이지만, C는 정책이 없어서 B의 hide를 그대로 물려받아 B 목록에서 사라집니다 —
D의 show는 여전히 유효하지만 그 앞(C)에서 막혀서 **도달할 수 없습니다.**

> (2026-08-26 확인 — **전체 경로를 직접 열어도 막힌다.** `caf_getattr`이 숨은 C에
> `-ENOENT`를 돌려주므로 커널의 경로 해석이 C에서 끝나고, D의 `caf_open`까지 가지
> 못한다. 예전에는 "경로를 알면 직접 열린다"고 적혀 있었으나 그렇지 않다 —
> **숨긴 것은 경로를 알아도 못 뚫는 것이 정본이다.** e2e `05` 케이스 6이 이걸 고정한다.)

→ 실무적으로: 깊이 중첩된 예외를 만들 땐 중간 폴더들에도 최소한 뭔가(`show` 등)를
걸어둬야 탐색기로 도달 가능합니다. (정책 설정기 웹 UI에서 "이 정책은 상위 경로 문제로
실제 도달 불가능"이라고 미리 경고해주는 기능을 나중에 고려할 수 있음 — 이번 설계
범위 밖.)

## auto_run과 접근 판정의 관계 (2단 구조)

`auto_run`의 "실행 트리거"와 "실제 파일 열기"는 서로 다른 두 시스템이 처리합니다:

1. **트리거 (`src/external_app.py`의 `ContextRegistry`)**: 마운트 트리 전체를 직접
   스캔해서 각 대상 **자신의 xattr만** 보고 auto_run 조건이 맞으면 `xdg-open`을 쏩니다.
   **조상 폴더의 정책을 전혀 보지 않습니다** — 순수하게 대상 자신의 xattr만 봅니다.
2. **실제 열기 (FUSE)**: `xdg-open`이 띄운 앱이 실제로 파일을 열 때는 여전히
   `caf_open` → `resolve_policy`를 거칩니다.

`policy_eval_line`이 `auto_run`을 인식하지 않으면(상태 코드 섹션 참고), 2번
단계에서 D 자신의 auto_run 줄이 무시되고 조상(B)의 deny를 그대로 상속받아 **실행은
시도되지만 실제로는 -EACCES로 열기가 실패**하는 상황이 생깁니다. `auto_run`을
`AUTO_RUN_ALLOW`(status 6)로 인식하게 하면, D 자신에서 탐색이 멈추고 조상의 deny를
상속받지 않아 **트리거와 실제 열기가 일치**하게 됩니다.

단, 같은 노드(D) 안에 `auto_run`과 **명시적** `deny`/`read_only`가 동시에 매치되면
여전히 `deny`/`read_only`가 이깁니다 (위험도 표 그대로) — 관리자가 D 자신에게 직접
막아놓은 걸 auto_run이 조용히 무시하면 안 되기 때문입니다.

## 엣지 케이스

- **루트 `"/"`**: 자기 자신의 xattr을 한 번 평가하고, 더 올라갈 부모가 없으므로 종료.
- **rename**: `from`, `to` 각각 독립적으로 `resolve_policy` 호출, 둘 중 하나라도 막히면
  전체 취소.
- **성능**: `entry_timeout`/`attr_timeout`/`negative_timeout`이 이미 0으로 설정돼 있어서
  (공유메모리 컨텍스트가 0.2초마다 바뀌므로 캐시를 못 씀) 매 연산마다 재평가는 원래
  하던 일. 조상 탐색은 `lgetxattr` 호출 수를 경로 깊이만큼 늘리지만, 실사용 경로 깊이에서는
  비용이 크지 않음. `matched_at_self` 추적은 정수 하나 더 기록하는 수준이라 추가 비용 없음.

  > **캐싱은 결국 `read` 경로에만 들어갔다** (2026-08-25 확인 — `read_policy_status()`,
  > `fuse_passthrough.c:1273`). 여기서 우려한 무효화 문제는 **문맥 세대(`ctx_generation`)로
  > 푼다** — `ctx_watch()` 가 변화를 보면 세대를 올리고, 캐시는 `(세대, 경로)` 가 같을 때만
  > 재사용한다. `__thread` 1엔트리라 스레드 간 공유도 없다. **다른 콜백은 여전히 매번
  > 재평가한다** — 그쪽은 호출 빈도가 낮아 캐시가 필요 없다.
- **status 1**: 명시적 `hide` 액션이 일치할 때 사용하는 분기이며,
  `severity_rank`에서 `4`와 동급으로 방어적으로 처리해두면 됨.

## 웹 UI 미리보기와의 관계

`api_server.py`의 `annotate_priority_preview`([api_server.py](../src/backend/api_server.py))가
이미 **같은 노드 안에서 show>deny>read_only 우선순위 판정**을 구현해서 정책 설정기 화면에
"지금 상태" 배지로 보여주고 있습니다 (hide는 위 표와 동일하게 deny와 동급으로 처리,
`auto_run`은 그 경쟁에 안 낌 — FUSE 쪽에서 `auto_run`을 이 문서처럼 접근 판정에
편입시키더라도, 이는 어디까지나 FUSE 내부의 조상 상속 처리를 위한 것이지 "auto_run이
deny/read_only/show와 위험도 경쟁을 한다"는 뜻은 아님. 웹 UI 미리보기가 auto_run을
경쟁에서 제외해 둔 건 여전히 맞는 모델).

> **2026-08-25 — 여기에 어긋남이 하나 생겼다**(결함 F-13).
> FUSE 쪽이 `deny+hide` 를 `deny` 위로 올린 반면(F-3 수정), `_policy_severity()` 는 아직
> `option`(hide)을 보지 않아 둘을 동급으로 친다. **한 파일에 `deny` 와 `deny+hide` 가 같이
> 걸리면 미리보기가 순서에 따라 엉뚱한 줄을 "지금 이기는 줄" 로 표시할 수 있다** —
> 차단 여부는 같으므로 화면 설명만 틀린다. `_policy_severity()` 에서 hide 를 4 로 올리면 된다.

다만 이 미리보기는 아래 두 가지를 아직 반영하지 않습니다:

- **조상 탐색 범위**: 스캔한 루트 폴더까지만 올라갑니다 (그 폴더를 벗어난 실제 마운트
  루트까지는 안 올라감) — FUSE는 실제 마운트 루트까지 올라가야 하므로 범위가 다릅니다.
- **도달 가능성(reachability)**: 위에서 설명한 "중간에 정책 없는 폴더가 있으면 하위의
  show/auto_run이 탐색기로 도달 불가능해진다"는 문제를 미리보기가 아직 감지/경고하지
  않습니다. 미리보기는 스캔한 폴더 안의 항목 하나하나에 대해서만 "지금 이게 이길까"를
  계산할 뿐, 그 항목까지 실제로 탐색기로 찾아갈 수 있는지는 확인하지 않습니다.

미리보기는 실제 `resolve_policy`를 호출하지 않는 완전히 독립된 파이썬 구현입니다 —
FUSE 쪽 로직이 위 설계와 다르게 구현되면 화면 예측과 실제 동작이 어긋날 수 있습니다.
