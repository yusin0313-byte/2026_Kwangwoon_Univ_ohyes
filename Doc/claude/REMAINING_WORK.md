> **[동결된 기록물]** 2026-08-09 시점, 브랜치 `test/expand-test-coverage` 기준이다.
> (2026-09-13 확인 — **인용한 파일·줄 번호는 현재 코드와 맞지 않는다.** 이후 `weekdays`·`mode:`·
> 복사 승계·분 단위 시간이 들어오며 줄이 크게 밀렸다. **고치지 않고 그대로 둔다** —
> 그 시점의 잔여 작업 목록이라는 것이 이 문서의 가치다.
> 지금의 할 일은 `기타/다음_할일_2026-09-06.md` 와 `기타/고칠것_우선순위.md` 가 정본이고,
> 산출물·문서 관점은 `기타/졸업작품_완성도_점검_2026-09-13.md` 다.)

# 남은 작업 / 부족한 부분 정리

| 항목 | 값 |
|---|---|
| 작성일 | 2026-08-09 |
| **최종 재검증** | **2026-08-09 (GitHub 최신 브랜치 pull 이후 전체 재확인)** |
| **대상 브랜치** | **`test/expand-test-coverage`** |
| 확인 방법 | 실제 소스 코드 정적 확인 |
| 실행 환경 | 확인 작업은 Windows에서 수행 (Ubuntu 실행 검증 아님) |

**재검증에서 바뀐 것**

| | 항목 | 사유 |
|---|---|---|
| ✅ 해결 | C-1 설치 패키지 누락 | `sulchi.sh` → `SETUP.sh`/`CHECK.sh` 교체, 누락 패키지 전부 반영 |
| ✅ 해결 | D-5 `dev_detector` 출력 잔존 | `context_aggregator.c`에 잔여 행 정리 루프 추가됨 |
| 🔻 완화 | D-4 하드코딩 | `CHECK.sh`가 `CAAFS_DONGLE`/`CAAFS_WIRED_IF` 환경변수 도입 |

**정합성 작업으로 처리 완료 (2026-08-09)** — 아래는 재검증에서 새로 찾은 뒤 곧바로 고친 항목이다.
계획서는 `plans/PLAN_문서스크립트_정합성_2026-08-09.md`, 백업은 `Claude/0809_2/`.

| | 항목 | 조치 |
|---|---|---|
| ✅ | C-2 `CHECK.sh` xattr 네임스페이스 오류 | `trusted.*` → `user.cafs.policy`, sudo 제거, 실제 백업 경로에서 검사 |
| ✅ | C-3 `SETUP.sh`가 없는 문서 인용 | `PROJECT_OVERVIEW.md` → `Makefile:30` / `의존성_패키지_목록.md` |
| ✅ | E-1 체크리스트 문서 stale | 239·253행을 위험도 순위 구현 반영으로 갱신 |
| ✅ | E-2 `인터페이스_명세서.md` 정책 포맷 구식 | 5절을 9~10필드 포맷으로 재작성 |
| ✅ | E-3 `CLAUDE.md`가 삭제된 스크립트 참조 | `sulchi.sh`/`Test2.sh` → `SETUP.sh`/`CHECK.sh`, 환경 세팅 절 신설 |
| ✅ | C-4 `의존성_패키지_목록.md` 오류 (작업 중 추가 발견) | 아래 C-4 참조 |
| ✅ | `Run_All.sh:191` stale 주석 | 해결 완료 표기로 교체 |

A(시나리오)·B(실환경 미검증)·D-1~D-4는 **변동 없이 그대로 유효**하다. 인용한 파일·라인
번호도 재확인 완료(`fuse_passthrough.c:98/346/376/482/829`, `external_app.py:36/347`,
`api_server.py:25/31/437/925`).

> 이 문서의 모든 파일·라인 참조는 **`test/expand-test-coverage` 브랜치 기준**이다. `main`이나 다른
> 브랜치에서는 줄 번호가 다를 수 있다.
>
> **자동 테스트는 실행하지 않았다**(프로젝트 실행 명령은 사용자가 직접 실행하는 규칙).
> 따라서 "테스트 20개 통과"는 `docs/FUSE_CHECKLIST_COMPLETION.md`의 주장이며, 이 문서에서 검증한
> 사실이 아니다.
>
> 관련 문서: `PolicyPriorityDesign.md`(설계), `docs/FUSE_CHECKLIST_COMPLETION.md`(체크리스트),
> `docs/FUSE_POLICY_WEB_UI_CODE_REVIEW.md`(코드 리뷰)

---

## 0. 한눈에 보기

| 우선순위 | 항목 | 분류 | 예상 규모 |
|---|---|---|---|
| **P0** | A. 시나리오가 `classroom` 하나뿐, 정책 세팅 자동화 없음 | 시나리오 | 반나절 |
| **P0** | B. auto_run / auto_close 실환경 e2e 미검증 → **2026-08-23 실측 완료.** auto_run 정상, **auto_close 결함 4종 확정** | 검증→수정 | 코드 수정 대기 |
| P1 | D-1. `/api/policies` 비재귀 — UI와 FUSE 판정 범위 불일치 | 코드 | 1~2시간 |
| P1 | D-2. CLI 설정기 11필드 vs WEB/API 9/10필드 불일치 | 코드 | 결정 필요 |
| P1 | B. Ubuntu 한글 인코딩 / xattr 지원 파일시스템 확인 | 검증 | 리허설 1회 |
| P2 | D-3. 죽은 코드 2건 (`legacy_context_monitor_thread`, `action_event.h`) | 정리 | 10분 |
| P2 | D-4. `Run_All.sh`/`Detector_test.sh` 하드코딩 (CHECK.sh는 해결됨) | 정리 | 30분 |
| ✅ | ~~C-1. 설치 패키지 누락~~ → `SETUP.sh`가 해결 | — | — |
| ✅ | ~~C-2. `CHECK.sh` xattr 네임스페이스 오류~~ → 수정 완료 | — | — |
| ✅ | ~~C-3. `SETUP.sh`의 없는 문서 인용~~ → 수정 완료 | — | — |
| ✅ | ~~C-4. `의존성_패키지_목록.md` 오류~~ → 수정 완료 | — | — |
| ✅ | ~~D-5. `dev_detector` 출력 잔존~~ → 코드에서 해결 | — | — |
| ✅ | ~~E-1 / E-2 / E-3. 문서 3건 불일치~~ → 수정 완료 | — | — |

**남은 것은 실질적으로 5개**다 — A, B, D-1, D-2, D-3(+D-4). 문서·스크립트 정합성 문제는
전부 정리되었다.

---

## A. 시나리오 (P0 — 지금 가장 비어 있는 부분)

### A-1. 시나리오가 하나뿐이다

```
scenarios/
└── classroom/                      ← 이것 하나가 전부
    ├── setup_classroom.sh
    ├── computer_network/           (14~43바이트 플레이스홀더 텍스트 3개)
    └── operating_system/           (19~34바이트 플레이스홀더 텍스트 3개)
```

CAAFS가 감지하는 문맥은 6가지(시간 / WiFi / 블루투스 / 프로세스 / 네트워크 / 장치)인데,
현재 시나리오는 그중 강의실 상황 하나만 상정한다. 발표에서 "문맥 인지"를 보여주려면
문맥이 **바뀌는** 장면이 필요하다.

**제안 — 문맥 축별로 최소 1개씩:**

| 문맥 축 | 시나리오 예 | 사용할 액션 |
|---|---|---|
| 시간 | 업무시간에만 열리는 문서 | `deny` / `show` |
| WiFi / network | 회사 WiFi를 벗어나면 기밀 폴더가 사라짐 | `deny` + `hide` |
| device | USB를 꽂으면 반출 대상 폴더가 읽기전용으로 | `read_only` |
| process | 특정 앱 실행 중일 때만 접근 허용 | `deny` / `show` |
| 복합 | 강의실(시간+WiFi) 진입 시 강의자료 자동 실행 | `auto_run` + `auto_close` |

### A-2. `setup_classroom.sh`가 정책을 걸지 않는다

`scenarios/classroom/setup_classroom.sh`는 `/tmp/fuse_root/classroom/` 아래에 **파일만 생성**한다.
`setfattr`로 `user.cafs.policy`를 세팅하는 부분이 전혀 없다. 즉 데모할 때마다 웹 UI에서
정책을 손으로 다시 입력해야 하고, 리허설과 본 발표의 정책이 달라질 위험이 있다.

**제안:** 시나리오별로 파일 생성 + 정책 xattr 세팅까지 한 번에 끝내는 스크립트로 확장한다.

```bash
# 예시 (9필드: rule_id|start|end|wifi|bt|process|network|device|action[|option])
setfattr -n user.cafs.policy \
  -v 'r1|9|18|X|X|X|X|X|deny|true' \
  "$CLASSROOM_DIR/operating_system/week01_lecture.pdf"
```

### A-3. 저장소의 더미 파일과 스크립트 생성물이 중복된다

`scenarios/classroom/**` 아래 파일들이 저장소에 커밋돼 있는데, `setup_classroom.sh`는 실행 시
`/tmp/fuse_root/classroom/`에 같은 이름의 파일을 **다시 만든다**. 어느 쪽이 진짜인지 헷갈린다.

**제안:** 저장소에는 스크립트만 두고 더미 파일은 빼거나, 반대로 스크립트가 저장소 파일을
복사하도록 바꿔서 출처를 하나로 만든다.

---

## B. 실환경 미검증 (P0~P1)

`docs/FUSE_CHECKLIST_COMPLETION.md` 5절의 체크박스 중 아직 열려 있는 것들이다. 전부
**Ubuntu에서 실제로 돌려봐야만** 알 수 있어서, 시나리오 리허설과 같이 처리하면 된다.

> **2026-08-23 갱신 — 아래 체크박스 3개는 확인됐다.** `QA/autorun/run.sh` 가
> 하드웨어 없이 13가지 조건으로 실측했다(`QA/autorun/결과_및_다음단계.md`).
>
> | 항목 | 결과 |
> |---|---|
> | 10초 이내 한 번만 열리는가 | ✅ 전 확장자 통과 |
> | 이탈 후 재진입하면 다시 열리는가 | ✅ 통과 (회차 13) |
> | **`auto_close` 가 실제 앱 창을 닫는가** | ❌ **LibreOffice 는 평소 경로에서도 실패.** 실패 방식이 넷 |
>
> **B-1 의 "best-effort" 진단은 지금도 맞지만 원인 분석이 낡았다.**
> 3단계 폴백이 문제가 아니라 **1단계에서 창을 잘못 지목하는 것**이 뿌리다
> (LibreOffice 스플래시를 문서 창으로 착각). `pkill -f` 폴백은 제거 대상이고,
> 고치는 방향은 `트러블슈팅/2026-08-18_auto_close가_자기창을_못닫음.md` 참조.

- [ ] 시간 조건 진입 시 10초 이내에 대상 파일이 **한 번만** 열리는가 (`auto_run`)
- [ ] 같은 활성 구간에서 중복 실행되지 않고, 이탈 후 재진입하면 다시 열리는가
- [ ] `auto_close`가 LibreOffice / Evince / Gedit 같은 실제 앱의 창을 닫는가
- [ ] Ubuntu에서 한글 파일명·로그 인코딩이 깨지지 않는가
- [ ] 백업 디렉토리(`/tmp/fuse_root`)의 파일시스템이 xattr을 지원하는가

### B-1. `auto_close`는 best-effort다 (구조적 한계)

`src/external_app.py`의 종료 경로는 3단계 폴백이다.

```
1) wmctrl -ic <window_id>        ← 창을 특정했을 때만 (external_app.py:255)
       ↓ 실패
2) process.terminate() / kill()
       ↓ 실패
3) pkill -f <file_path>          ← 같은 경로를 인자로 가진 무관한 프로세스까지 죽을 수 있음
                                   (external_app.py:273)
```

`wmctrl`이 없으면 1단계가 통째로 건너뛰어진다(`shutil.which("wmctrl")` 검사,
`external_app.py:167`, `199`, `255`). **시연 PC에 `wmctrl`이 설치돼 있는지 사전 확인이 필요하다.**
3단계까지 가면 의도치 않은 프로세스가 종료될 수 있으므로, 시연 앱은 1~2개로 고정하고
미리 종료 범위를 확인해두는 것이 안전하다.

---

## C. 환경 / 설치

### C-1. ~~`sulchi.sh`의 apt 목록 점검~~ → **해결됨 (2026-08-09 재검증)**

`sulchi.sh`가 삭제되고 `SETUP.sh`(1회 환경 세팅) + `CHECK.sh`(데모 직전 점검)로 대체되었다.
이전에 지적한 누락 패키지가 **전부 들어갔다** — `SETUP.sh:24-26`:

```bash
sudo apt install -y build-essential pkg-config libglib2.0-dev libfuse3-dev \
  fuse3 libudev-dev libncurses-dev wpasupplicant iw network-manager wmctrl \
  gnome-terminal python3-tk python3-nautilus attr
```

`CHECK.sh`는 한발 더 나아가 `pkg-config --exists fuse3 / gio-2.0 / libudev`(2b절),
필수 명령 15종(2절), Python 패키지 5종(2c절)까지 점검한다. **이 항목은 더 이상 할 일이 없다.**

### C-2. ~~`CHECK.sh`가 잘못된 xattr 네임스페이스를 검사한다~~ → **수정 완료 (2026-08-09)**

> **조치**: `CHECK.sh` 10절을 아래 "제안" 방향대로 교체했다. `trusted.caafs.probe` →
> `user.cafs.policy`, `sudo` 제거, 검사 위치를 `mktemp`(=`/tmp`) → `${CAAFS_ROOT_DIR:-/tmp/fuse_root}`로
> 변경하고 실패 시 fstype과 tmpfs 커널 요건을 함께 출력한다. `CHECK.sh`의 "읽기 전용" 원칙을
> 지키려고 백업 디렉터리를 만들지는 않고, 없으면 상위 디렉터리에서 대리 검사 후 WARN을 낸다.
> `SETUP.sh:130`의 B-7 주석도 함께 정정했다. **실제 동작 확인은 Ubuntu에서 `bash CHECK.sh` 실행 필요.**
>
> 아래는 판단 근거 기록이다.

`CHECK.sh:187-200`(10절)은 정책 저장 가능 여부를 `trusted.*`로 확인한다.

```bash
sudo setfattr -n trusted.caafs.probe -v 1 "$TF"   # CHECK.sh:192
```

그런데 **프로젝트는 `trusted.*`를 전혀 쓰지 않는다.** 코드베이스 전체가 `user.cafs.policy`
(`user.*` 네임스페이스)를 쓴다 — 확인된 곳 7개:

| 위치 | 값 |
|---|---|
| `src/fuse_passthrough.c:384` | `lgetxattr(..., "user.cafs.policy", ...)` |
| `src/backend/api_server.py:25` | `XATTR_KEY = "user.cafs.policy"` |
| `src/external_app.py:56` | `self.xattr_key = "user.cafs.policy"` |
| `policy-manager/Policy_CLI/cli_configurator.py:343` | 동일 |
| `tests/c/test_fuse_integration.c:53` | `lsetxattr(..., "user.cafs.policy", ...)` |
| ~~`tests/manual/check_auto_run_scope.sh:29`~~ (2026-08-23 폐기 → `QA/autorun/`) | `XATTR_KEY="user.cafs.policy"` |
| `src/frontend/src/App.jsx:581` | UI 안내 문구 |

두 네임스페이스는 제약이 **정반대**라서, 이 검사는 실제 동작을 검증하지 못한다.

| | `trusted.*` (CHECK.sh가 검사) | `user.*` (실제 사용) |
|---|---|---|
| 권한 | root(CAP_SYS_ADMIN) 필요 | 파일 소유자면 가능 |
| tmpfs | 지원 | **커널 6.6 미만에서 미지원** |
| 일반 파일 외 | 제한 없음 | 심볼릭 링크·특수 파일 불가 |

즉 `trusted.*` 검사가 초록불이어도 `user.*` 쓰기는 실패할 수 있다(그 반대도 가능).
`CHECK.sh:198`이 `/tmp`의 fstype을 출력하며 "실제 대상 FS 기준 재확인 필요"라고 단서를 단 것을
보면 파일시스템 쟁점 자체는 인지하고 있었으나, 검사 대상 네임스페이스가 어긋났다.

> Ubuntu 22.04 기본 설치에서 `/tmp`는 tmpfs가 아니라 루트 ext4에 있으므로 실제로는 문제없이
> 동작할 가능성이 높다. 다만 `/tmp`를 tmpfs로 올린 환경이라면 커널 6.6 미만에서 `user.*`가
> 막힌다 — 22.04의 기본 커널은 5.15다.

**제안 — 실제 백업 경로에 실제 키로, sudo 없이 검사:**

```bash
# 실제 백업 디렉토리(src/fuse_passthrough.c:98 의 rootdir)를 대상으로
PROBE_DIR="${CAAFS_ROOT_DIR:-/tmp/fuse_root}"
mkdir -p "$PROBE_DIR" && TF="$PROBE_DIR/.xattr_probe"
: > "$TF"
if setfattr -n user.cafs.policy -v 'probe' "$TF" 2>/dev/null; then
    ok "user.* 쓰기 가능 (fstype: $(stat -f -c %T "$PROBE_DIR"))"
else
    bad "user.* 쓰기 실패 — $PROBE_DIR 의 파일시스템이 user 네임스페이스 xattr 미지원"
fi
rm -f "$TF"
```

`SETUP.sh:130`의 주석(B-7)도 같은 오류를 담고 있으니 함께 고치면 된다.

### C-3. ~~`SETUP.sh`가 존재하지 않는 문서를 인용한다~~ → **수정 완료 (2026-08-09)**

`SETUP.sh`의 검증 근거 주석 두 곳이 없는 `PROJECT_OVERVIEW.md`를 출처로 들고 있었다.

| 위치 | 이전 | 변경 후 |
|---|---|---|
| `B-5` | `PROJECT_OVERVIEW 5.1 이 언급` | `requirements.txt`, `Doc/claude/의존성_패키지_목록.md` 2절 + `src/requirements.txt` 부재 명시 |
| `B-6` | `[출처: PROJECT_OVERVIEW.md 5.2]` | `[출처: Makefile:30]` |

### C-4. ~~`의존성_패키지_목록.md`의 설치 명령이 실패한다~~ → **수정 완료 (2026-08-09)**

정합성 작업 중 `grep`으로 추가 발견한 항목이다. 4절의 설치 명령을 그대로 복사해 실행하면
**apt 단계에서 실패한다.**

| 문제 | 내용 |
|---|---|
| `nautilus-python` | apt 패키지가 아니라 **소스 패키지명**. 설치 대상은 `python3-nautilus` |
| `rfkill` | jammy에 단독 패키지가 없다. `util-linux`에 포함 — 같은 문서 1.2절도 "(util-linux 포함)"이라 적어놓고 설치 목록에는 넣어 모순이었다 |
| `src/requirements.txt` | 존재하지 않는 파일을 `pip3 install -r` 대상으로 지정 |
| 누락 | `attr`, `fuse3`가 목록에 없었다 |

추가로 `sulchi.sh` / `Test2.sh`를 근거로 인용한 8곳을 `SETUP.sh` / `CHECK.sh` / `Run_All.sh`로
교체하고, 4절을 "`bash SETUP.sh` 권장 + 수동 설치 시 주의 3가지" 구조로 재작성했다.
백업 경로의 `user.*` xattr 지원 요건도 1.4절에 추가했다.

---

## D. 코드 정리 (P1~P2)

### D-1. `/api/policies`가 직속 자식만 조회한다 (P1)

`src/backend/api_server.py:437`이 `os.listdir`을 쓴다. 반면 FUSE의 `resolve_policy()`는
대상 경로에서 **루트까지 거슬러 올라가며** 정책을 찾는다(`src/fuse_passthrough.c:482`).

```
FUSE 판정 범위                     웹 UI 표시 범위
  /classroom/os/lecture.pdf          /classroom/os/  폴더를 열었을 때
    ↑ 자기 자신                        - 폴더 자체 정책 (스캔 폴더 자체)
    ↑ /classroom/os                    - 직속 자식들의 정책
    ↑ /classroom       ← 여기 정책도     ← /classroom 의 정책은 안 보임
    ↑ /                  실제로 적용됨
```

깊게 중첩된 폴더 구조로 시연하면 **UI에는 안 보이는 조상 정책 때문에 파일이 막히는** 상황이
생길 수 있다. 조치는 둘 중 하나다.

- (간단) 시나리오 폴더 구조를 얕게 유지하고, 정책은 시연할 폴더에 직접 건다
- (제대로) `/api/policies`에 조상 정책 표시를 추가한다 — `find_rule_id_conflict`가 이미
  `os.walk`를 쓰고 있으므로(`api_server.py:940`) 재귀 자체는 어렵지 않다

### D-2. CLI 설정기가 WEB/API와 어긋난다 (P1 — 결정 필요)

`policy-manager/Policy_CLI/cli_configurator.py`는 두 가지가 다르다.

- **정책 포맷**: 11필드 생성 + `auto_close`를 독립 액션으로 취급
  (WEB/API는 9/10필드 + `option` 필드, `api_server.py:31`, `877`, `925`)
- **`Context` 구조체 미러**: `connected_bt` 필드 누락, `process`/`connected_Wifi` 순서가
  `include/caafs_struct.h`와 다름 → 공유 메모리를 읽으면 값이 밀린다

**결정할 것:** ① WEB/API에 맞춰 고친다 ② legacy로 표시하고 발표 경로에서 제외한다.
지금 상태로 CLI를 시연에 쓰면 잘못된 정책이 만들어진다.

### D-3. 죽은 코드 (P2)

| 대상 | 위치 | 상태 |
|---|---|---|
| `legacy_context_monitor_thread()` | `src/external_app.py:347` | 호출되지 않음. 시간 조건만 보던 옛 버전 |
| `include/action_event.h` | — | 전체 소스에서 include 0회 |

`legacy_context_monitor_thread`는 특히 "시간만 평가하던" 옛 로직이라, 실수로 다시 연결되면
이미 고친 결함이 되살아난다. 삭제 권장.

### D-4. 하드코딩된 하드웨어 값 (P2)

| 값 | 위치 | 상태 |
|---|---|---|
| `wlx90de803214ba` | `CHECK.sh:11` | **개선됨** — `CAAFS_DONGLE` 환경변수로 덮어쓸 수 있음 |
| `ens33` | `CHECK.sh:12` | **개선됨** — `CAAFS_WIRED_IF` 환경변수 |
| `wlx90de803214ba` | `Run_All.sh:55`, `Detector_test.sh:42` | 여전히 하드코딩 |
| `ens33` | `Run_All.sh:89`(down), `cleanup()`(up 복구) | 여전히 하드코딩 |
| `/tmp/fuse_root` | `src/fuse_passthrough.c:98` | 백업 경로가 소스에 고정 |

신규 `CHECK.sh`는 두 값을 환경변수로 뺐다(`${CAAFS_DONGLE:-wlx90de803214ba}`). **실행 스크립트인
`Run_All.sh` / `Detector_test.sh`도 같은 방식으로 맞추면** 동글을 바꿔도 한 군데만 고치면 된다.
`SETUP.sh`의 마지막 안내(A-4)도 "CAAFS_DONGLE 기본값과 일치?"를 확인하라고 이미 안내하고 있어,
실행 스크립트만 따라가면 앞뒤가 맞는다.

### D-5. ~~`dev_detector` 출력 잔존~~ → **해결됨 (2026-08-09 재검증)**

`Run_All.sh:191`의 개발자 메모는 이제 **stale**이다.

```
# remove의 경우, 모니터링용 출력을 안지우는 경우가 있었음 코드 수정 필요.
```

`src/context_aggregator.c`에 항목 수가 줄었을 때 남은 행을 지우는 루프가 들어가 있다.

```c
// BT — context_aggregator.c:189
for (; i < MAX_BT_SHOW; i++) { move(LINE_BT + 1 + i, 0); clrtoeol(); }
// 장치 수가 줄었을 때 이전 행이 화면에 남는 문제 제거

// DEVICE — context_aggregator.c:429-433
for (int i = print_count; i < MAX_DEV_SHOW; i++) {
    move(LINE_DEVICE + 1 + i, 0);
    clrtoeol();
}
```

WiFi(302행), CONNECTED BT(234행), PROCESS(532행) 구간에도 같은 처리가 있다.
**`Run_All.sh:191`의 주석만 지우면 된다.**

### D-6. `임시 value` 상수들 (P2 — 정보)

```c
include/context_aggregator.h:18-22   MAX_POLICIES 64, MAX_POLICY_LENGTH 512,
                                     MAX_PATH_LENGTH 256, EPOLL_SIZE 50   /*임시 value*/
include/caafs_socket.h:20            BT_LIST_MAX 10                       /*임시*/
```

발표 규모에서는 문제될 값이 아니다. 다만 "임시"라고 적혀 있으니, 질문이 나올 것에 대비해
근거를 정해두거나 주석을 정리해두면 좋다.

---

## E. 문서 동기화 — **전부 수정 완료 (2026-08-09)**

E-1·E-2·E-3 모두 처리했다. 아래는 무엇을 왜 고쳤는지의 기록이다.

### E-1. ~~체크리스트 문서가 코드보다 뒤처진 곳~~ → 수정 완료

`docs/FUSE_CHECKLIST_COMPLETION.md:253`

> | P1 | 복수 정책 충돌 | 첫 비허용 평가 결과 즉시 반환 (변경 없음) | ... |

실제 코드는 이미 **위험도 순위 방식**으로 개선돼 있다. `evaluate_policy_node()`가
`policy_severity()`로 순위를 매겨 가장 높은 것을 고른다(`src/fuse_passthrough.c:444`, `477-607`
— 2026-08-25 확인, 팀원 코드 이식으로 줄번호가 밀렸다).

**조치**: 239행 체크박스와 253행 표를 모두 "해결됨"으로 갱신하고 근거 라인을 달았다. 같은 문서
243행의 `legacy_context_monitor_thread` 라인 참조도 실제와 어긋나 있어 함께 고쳤다
(`src/external_app.py:333-370` → `:347`).

### E-2. ~~`Doc/claude/인터페이스_명세서.md`의 정책 포맷이 구식이다~~ → 수정 완료

새로 추가된 문서인데 5절의 정책 포맷이 **실제 코드보다 두 세대 뒤처져 있었다.**
팀이 이 문서를 참조 기준으로 쓰면 잘못된 정책을 만들게 되므로 5절 전체를 재작성했다
(9~10필드 표, `network`/`device` 조건, 4액션 + `option`, 하위호환, 파서 3곳 위치).

```
문서 기재 (7~8필드)
rule_id|start|end|wifi_bssid|bt_mac|[process_path|]action[|auto_close]

실제 코드 (9~10필드)
rule_id|start|end|wifi|bt|process|network|device|action[|option]
```

| 항목 | 문서 기재 | 실제 코드 |
|---|---|---|
| 필드 수 | 7~8 | **9~10** (`api_server.py:925` `format_policy_string()`) |
| `network` 조건 | 없음 | 있음 (`gw:` / `subnet:` / `vpn:` / `connected_wifi:`) — `policy_eval.c:123` |
| `device` 조건 | 없음 | 있음 (`device:<subsystem>:<model>:<serial>:<name>`) — `policy_eval.c:147` |
| 액션 목록 | `hide`/`deny`/`read_only`/`auto_run` | `deny`/`read_only`/`auto_run`/**`show`** (`api_server.py:31` `VALID_ACTIONS`) |
| `hide` | 독립 액션으로 기재 | 액션 아님. `deny`의 `option` 필드 |

같은 문서 6절("참고 / 알려진 이슈")의 두 항목(`action_event.h` 미사용, CLI 구조체 불일치)은
이 문서의 D-2·D-3과 일치하며 **정확하다**.

### E-3. ~~`CLAUDE.md`가 삭제된 스크립트를 참조한다~~ → 수정 완료

`sulchi.sh`와 `Test2.sh`는 이 브랜치에 존재하지 않는데 CLAUDE.md가 아직 언급하고 있었다.

| 위치 | 이전 | 변경 후 |
|---|---|---|
| 작업 규칙 2번 | `./sulchi.sh`, `Test2.sh` 예시 | `SETUP.sh`, `CHECK.sh`, `test.sh`, `Run_All.sh`, `Detector_test.sh` |
| 빌드 섹션 | "apt 패키지 목록은 `sulchi.sh` 참고" | `SETUP.sh:24-26` + `Doc/claude/의존성_패키지_목록.md` |
| — | (없음) | **"환경 세팅" 절 신설** — `SETUP.sh` → `CHECK.sh` 진입 경로와 각 스크립트가 하는 일 |

CLAUDE.md의 나머지(테스트 섹션, 정책 포맷 9/10필드, FUSE 평가 함수명, 로그 경로)는
2026-08-09 동기화분이 그대로 살아 있어 **정확하다**.

---

## F. 참고 — 이미 구현이 끝난 것 (재확인 불필요)

`PolicyPriorityDesign.md`가 "이렇게 구현하라"고 설계한 내용은 **전부 실제 코드에 반영돼 있다.**
아래는 코드에서 직접 확인한 것이므로, 남은 작업 목록에서 제외해도 된다.

| 설계 항목 | 구현 위치 |
|---|---|
| 같은 노드 내 위험도 순위 (2026-08-25 확인 — `show` 5 > `deny+hide` 4 > `deny` 3 > `read_only` 2 > `auto_run` 1. hide 분리는 결함 F-3 수정분이라 설계 문서보다 한 단계 많다) | `fuse_passthrough.c:444` `policy_severity()` |
| 노드 하나의 여러 정책 줄 평가 | `fuse_passthrough.c:477` `evaluate_policy_node()` |
| 부모 → 루트 상속 탐색 | `fuse_passthrough.c:609` `resolve_policy()` |
| 상태 코드 확장 (`SHOW`=5, `AUTO_RUN`=6) | `include/policy_eval.h:8` `enum PolicyStatus` |
| 폴더 자신의 hide는 폴더를 숨기지 않고 자식에 상속 | `fuse_passthrough.c:829` |
| 조건 6종 AND 평가 (시간/WiFi/BT/process/network/device) | `src/policy_eval.c:170` `policy_eval_line()` |
| 9/10필드 직렬화 + 4/6/7/8필드 하위호환 | `api_server.py:877,925` / `policy_eval.c:200-215` |

---

## G. 권장 진행 순서

문서·스크립트 정합성(C-2·C-3·C-4·E-1·E-2·E-3)은 2026-08-09에 전부 처리했다. 남은 순서는 이렇다.

```
1. A    시나리오 확정 + 세팅 스크립트 작성          ← 지금 여기
        └ D-1(폴더 깊이)을 감안해 구조를 얕게 잡는다
2. B    Ubuntu 리허설: SETUP.sh → CHECK.sh → test.sh run
        ├ 열려 있는 체크박스 소진
        └ 수정한 CHECK.sh 10절(user.* xattr 검사)이 제대로 도는지도 이때 확인
3. D-2  CLI 처리 방향 결정 (수정 or legacy 표시)
4. D-3  죽은 코드 삭제 + D-4 실행 스크립트 하드코딩 정리
```

`B` 단계에서 **수정한 `CHECK.sh`의 실제 동작 확인**이 함께 필요하다. Windows에서 정적으로 고친
것이라 `bash -n` 문법 검사만 통과한 상태다.

`B`의 미검증 항목 대부분이 실제로 돌려봐야 아는 것들이라, **시나리오 리허설이 곧 검증**이 된다.
그래서 코드 정리(D)보다 시나리오(A)를 먼저 하는 편이 효율적이다.
