# 7월 20일/21일 FUSE 준비 체크리스트 완료 점검표

> 최초 점검 기준: 2026-07-20 저장소 코드 및 테스트
> **갱신 기준: 2026-07-28, 커밋 `4530a4d`(2026-07-22)까지 반영**
> 상세 분석: `docs/FUSE_POLICY_WEB_UI_CODE_REVIEW.md`
> 상태 표기: **완료**는 정적 코드 근거와 문서화가 완료되었다는 의미이며, **확인 필요**는 실제 Ubuntu/FUSE 실행 환경 검증 또는 요구사항 결정이 남았다는 의미다.
>
> **2026-09-06 — 이 표는 2026-07-28 시점의 스냅샷이다.** 이후 추가된 것들
> (`connected_bt:` 조건과 대시보드 표시, 분 단위 시간 `H:M`, 복사 시 정책 승계,
> `auto_close` 의 UNO 저장)은 **반영돼 있지 않다.** 항목별 완료 판정을 지금 기준으로 쓰지 말고,
> **현재 구현 상태는 `CLAUDE.md`, 검증 커버리지는 `QA/테스트_매트릭스.md` 를 정본으로 볼 것.**
>
> **갱신 요약**: 2026-07-20 시점에 P0로 지적됐던 "최신 9/10필드 `auto_run` 정책 파서 위치 불일치"와 "자동실행이 시간 외 문맥을 평가하지 않음" 두 결함은 `b4f05fc`/`4530a4d` 커밋(2026-07-22)에서 해결되었다. 단위 테스트는 15개 → **20개**로 늘었고 전부 통과한다. 아래 표와 우선순위 목록을 이에 맞춰 갱신했다.

## 1. 전체 완료 현황

| 체크리스트 | 상태 | 문서화 결과 | 대표 근거 |
|---|---|---|---|
| 공식 액션 4가지 명시 | 완료 | `deny`, `read_only`, `auto_run`, `show`로 확정 | `src/frontend/src/App.jsx:27`, `src/backend/api_server.py:22-29` |
| 액션별 책임과 실행 경로 | 완료 | FUSE 집행과 외부 앱 집행을 분리해 정리 | `src/fuse_passthrough.c:333-414`, `663-717`; `src/external_app.py:216-262` |
| 액션 간 중복 분석 | 완료 | `show`의 명시적 허용 override와 옵션형 `hide`/`auto_close`를 정리 | `src/policy_eval.c`; `src/fuse_passthrough.c` |
| 4가지 액션의 충분성 판단 | 완료 | 파일시스템 권한 상태 공간에는 충분하나 `show` 의미는 추가 확정 필요로 결론 | 아래 2.2~2.5 및 상세 문서 3.0~3.5 |
| 자동실행 전체 흐름 | 완료 | xattr 스캔 → 레지스트리 → 전 문맥 AND 평가 → `xdg-open` → 창 추적 → 재진입 제어를 정리 | `src/external_app.py:47-90`, `216-262`, `375-408` |
| 자동실행 파서 위험 | **해결됨** | 최신 9/10필드와 감시기 필드 위치가 일치하도록 수정되고 단위 테스트로 검증됨 | `src/external_app.py:92-130`; `tests/test_external_app.py:72-92` |
| 자동 닫기 옵션과 종료 방식 | 완료 | UI 노출 조건, 직렬화, 창 우선 종료 후 `terminate/kill/pkill` 폴백 동작을 정리 | `src/frontend/src/App.jsx:610-620`; `src/external_app.py:151-262` |
| WEB UI 화면/컴포넌트 | 완료 | System Overview, Dashboard, PolicyForm, File Browser, PolicyTable 구성 정리 | `src/frontend/src/App.jsx:284-311`, `325-432`, `459-644`, `645-866`, `867-1006` |
| API/xattr/FUSE 단계별 흐름 | 완료 | 조회·저장·수정·삭제와 집행 연결을 정리 | `src/backend/api_server.py:290-497`, `645-725`; `src/fuse_passthrough.c:421-455` |
| 기능별 동작 방식 표 | 완료 | 아래 4.2에 사용자 기능 단위로 정리 | 각 행의 근거 참조 |
| 코드 변경 없이 문서만 생성/수정 | 완료 | 이번 갱신도 `docs/` 아래 Markdown만 변경 | `git status --short`로 확인 |
| 단위 테스트 | 완료 | **20개** 전체 통과 (기존 15개 + 자동실행 관련 5개 추가) | `python -m unittest discover -s tests -v` |
| Ubuntu/FUSE 통합 시연 | 확인 필요 | 현재 Windows 작업 환경에서는 실제 데몬·xattr·`xdg-open`·`wmctrl` 통합 실행을 검증하지 않음 | 아래 6절 |

## 2. 체크리스트 1 — 액션 종류 충분성 검증

### 2.1 공식 액션은 정확히 4가지

WEB UI와 Flask API가 공통으로 인정하는 공식 액션은 다음 네 가지다. (변경 없음)

```text
deny, read_only, auto_run, show
```

- 프런트엔드 선택 목록: `src/frontend/src/App.jsx:27`, `585-598`
- 백엔드 허용 집합과 검증: `src/backend/api_server.py:22-29`, `419-424`
- `auto_close`가 독립 액션이 아님을 확인하는 테스트: `tests/test_api_server.py:48-71`
- legacy `hide`가 독립 액션이 아님을 확인하는 테스트: `tests/test_api_server.py:81-124`

### 2.2 액션별 책임·실행 경로·근거

충분성 판단은 프런트엔드 타입 정의가 아니라 다음 파일시스템 상태 공간에서 출발한다.

| 파일시스템이 구분해야 할 결과 | 필요한 이유 | 담당 액션 | 구현 결과 |
|---|---|---|---|
| 접근 거부 | 보호 대상에 대한 읽기·쓰기 접근을 모두 막아야 함 | `deny` | open/write에 `-EACCES` |
| 읽기 허용·쓰기 차단 | 열람은 가능하되 변조를 막아야 함 | `read_only` | read 허용, 쓰기 open/write 거부 |
| 허용·표시 | 제한하지 않는 정상 상태를 표현해야 함 | `show` | 명시적 허용 상태로 부모 제한 탐색 중단 |
| 조건부 외부 실행 | 권한과 별개로 문맥 진입 시 파일을 능동적으로 열어야 함 | `auto_run` | Python 외부 앱이 전 문맥 AND 평가 후 `xdg-open` 실행 |

이 네 행 중 앞의 세 행은 파일 접근 권한의 상태이고, 마지막 행은 파일시스템 정책에 결합된 부가 실행 차원이다.

| 액션 | 책임 | 정책 저장 | 실행 경로 | 최종 효과 | 핵심 근거 |
|---|---|---|---|---|---|
| `deny` | 조건 일치 시 파일 접근 차단 | `action=deny`, 선택 시 `option=hide` | xattr → FUSE `policy_eval_line` → `caf_open`/`caf_write` | open과 write에 `-EACCES`; hide 옵션이면 `readdir`에서도 제외 | `src/policy_eval.c`; `src/fuse_passthrough.c` |
| `read_only` | 읽기는 허용하고 쓰기 제한 | `action=read_only` | xattr → FUSE 평가 → open flag와 write 검사 | 쓰기 open/write 거부, read 허용 | `src/fuse_passthrough.c:408-410`, `674-693`, `709-717` |
| `auto_run` | 문맥 진입 시 파일을 능동적으로 열기 | `action=auto_run`, 선택 시 `option=auto_close` | 외부 앱이 xattr 스캔 → 전 문맥 AND 조건 판정 → `xdg-open` | 활성 구간 최초 진입에 한 번 파일 열기 | `src/external_app.py:47-90`, `279-329`, `375-408` |
| `show` | 명시적 허용/표시 의도 | `action=show` | `policy_eval_line`이 `POLICY_SHOW` 반환 | 현재 노드에서 부모 제한 탐색 중단 | `src/policy_eval.c`; `src/fuse_passthrough.c` |

실행 경로는 두 계열이다.

```text
접근 제어 계열: deny / read_only / deny+hide
  user.cafs.policy -> FUSE 평가 -> open/write/readdir에서 집행

능동 실행 계열: auto_run / auto_run+auto_close
  user.cafs.policy -> external_app 레지스트리(전 문맥 AND 평가) -> xdg-open/창 추적/종료 시도

기본 허용 계열: show
  user.cafs.policy -> FUSE 평가 결과 0 -> 별도 집행 없음
```

### 2.3 겹치는 부분

(내용 변경 없음)

| 대상 | 겹치는 부분 | 구분되는 부분 | 판단 |
|---|---|---|---|
| `deny`와 `read_only` | 둘 다 쓰기를 차단 | `deny`는 읽기 포함 접근 전체를 막고 `read_only`는 읽기를 허용 | 중복이 아니라 강도가 다른 접근 제어 |
| `deny`와 `deny + hide` | 접근 차단 효과 동일 | hide 옵션은 디렉터리 목록 노출까지 제거 | 새 액션보다 옵션이 적절 |
| `auto_run`과 `auto_close` | 같은 자동실행 생명주기 | auto_close는 문맥 이탈 후 종료 동작만 추가 | auto_close는 독립 액션이 아닌 옵션이 적절 |
| `show`와 정책 없음 | 정책 없음은 부모 탐색을 계속하고 `show`는 탐색을 중단 | 명시적 override 구현 | 중복 아님 |
| `auto_run`과 접근 제어 액션 | 동일 문맥 정책 형식을 사용 | 자동실행은 권한 통제가 아니라 능동 동작 | 별도 액션 축으로 필요 |

### 2.4 최종 판단 문장

> **파일시스템 접근 제어의 핵심 상태 공간은 `deny`의 접근 거부, `read_only`의 읽기 허용·쓰기 차단, `show`의 명시적 허용 예외와 부가 기능인 `auto_run`의 조건부 외부 실행으로 커버 가능하다. 같은 노드에서는 `show > deny > read_only` 순위를 적용하고, 다른 노드에서는 대상에 더 가까운 정책이 우선한다. `hide`와 `auto_close`는 각각 표시·탐색 차단과 실행 생명주기를 조정하는 옵션이다.**

발표에서는 "액션 개수 부족"보다 "액션 의미와 집행 경로의 분리"를 강조하는 편이 정확하다. 현재 요구 범위에서 새로운 액션을 추가할 근거는 부족하다.

### 2.5 발표용 1분 설명

> 액션 수의 충분성은 파일시스템이 제공해야 할 권한 상태로 판단했습니다. 전체 거부, 읽기 전용, 정상 허용을 `deny`, `read_only`, `show`가 담당하며, `show`는 부모 제한을 해제하는 명시적 허용입니다. `auto_run`은 FUSE에서는 허용 상태이고 실제 실행 생명주기는 외부 앱이 담당합니다.

## 3. 체크리스트 2 — 자동실행과 자동 닫기

### 3.1 자동실행 전체 흐름

| 단계 | 동작 | 코드 근거 |
|---|---|---|
| 1. 정책 저장 | WEB UI가 `POST /api/policy`로 `auto_run` 정책을 보내고 백엔드가 `user.cafs.policy` xattr에 저장 | `src/frontend/src/App.jsx:151-167`; `src/backend/api_server.py:387-458` |
| 2. 대상 검색 | 외부 앱이 마운트 경로 아래 파일을 재귀 순회하고 xattr을 읽음 | `src/external_app.py:47-66` |
| 3. 레지스트리 등록 | action을 `auto_run`으로 인식하면 `파일경로#rule_id` 키로 시간·Wi-Fi·BT·process·network·device·auto_close 값을 모두 보관 | `src/external_app.py:68-90` |
| 4. 주기 검사 | 매 루프마다 정책을 재스캔(추가/삭제 반영)하고 Flask에서 현재 문맥을 가져옴 | `src/external_app.py:375-380` |
| 5. 조건 판정 | 시간은 `X`가 항상 활성, 일반/자정 횡단 범위 구분. Wi-Fi/BT/process/network/device는 미지정이면 통과, 지정 시 교집합 필요 | `src/external_app.py:279-329` |
| 6. 최초 실행 | 전 조건이 활성이고 아직 triggered가 아니면 `xdg-open <file>` 실행, `auto_close`면 창도 함께 추적 | `src/external_app.py:216-226`, `390-399` |
| 7. 중복 방지 | 활성 구간에는 `triggered` 집합으로 재실행 방지 | `src/external_app.py:43`, `390` |
| 8. 문맥 이탈 | `auto_close`면 창/프로세스 종료 시도 후 triggered 해제 | `src/external_app.py:402-406` |
| 9. 감시 간격 | 한 루프 종료 후 10초 대기 | `src/external_app.py:408` |

발표용 설명:

> 자동실행은 FUSE open 요청에서 실행되는 기능이 아니라 별도의 외부 앱이 담당한다. 외부 앱은 정책 xattr을 주기적으로 스캔하고, 시간뿐 아니라 Wi-Fi·BT·프로세스·네트워크·장치 문맥까지 모두 만족하는 최초 시점에 `xdg-open`을 호출한다. 같은 활성 구간에서는 중복 실행하지 않고, 문맥을 벗어나면 상태를 초기화해 다음 진입 때 다시 실행한다.

### 3.2 정책 필드 수·파서 불일치 위험 — 해결됨 (2026-07-22)

> 2026-07-20 시점: 백엔드의 최신 정책 형식은 다음 9개 필드에 액션별 옵션이 있을 때 10번째 필드를 붙인다.
>
> ```text
> rule_id|start|end|wifi|bt|process|network|device|action[|option]
> ```
>
> 그러나 당시 `external_app.py:62-64`는 길이가 8 이상이면 항상 action을 `parts[6]`, option을 `parts[7]`에서 읽어, 최신 형식의 `network`/`device` 위치를 잘못 action/option으로 해석했다. WEB UI가 저장한 최신 9/10필드 `auto_run`이 레지스트리에 등록되지 않을 위험이 있었다.

**현재 상태**: `b4f05fc`(`Evaluate auto-run policies against all contexts`) 커밋에서 `ContextRegistry._parse_policy`가 재작성되어 필드 개수(4/6/7/8/9/10)별로 명시적으로 분기한다 (`src/external_app.py:92-130`). 9필드와 10필드 케이스는 백엔드 직렬화 형식과 정확히 같은 위치에서 `wifi`, `bt`, `process`, `network`, `device`, `action`, `option`을 읽는다. 단위 테스트 `test_latest_policy_format_registers_all_context_dimensions`(`tests/test_external_app.py:72-92`)가 최신 10필드 정책이 모든 문맥 차원과 함께 레지스트리에 등록되는지 검증하며 통과한다.

추가로, 자동실행 레지스트리는 이제 시간 범위뿐 아니라 Wi-Fi/BT/process/network/device 조건도 함께 보관하고 평가한다 (`src/external_app.py:79-86`, `279-329`). FUSE 접근 제어와 자동실행 양쪽이 동일하게 모든 조건을 AND로 검사한다 (`src/fuse_passthrough.c:391-397` ↔ `src/external_app.py:323-329`).

### 3.3 자동 닫기 옵션과 실제 종료 방식

| 항목 | 동작 | 근거 |
|---|---|---|
| UI 노출 | Action이 `auto_run`일 때만 체크박스 표시 | `src/frontend/src/App.jsx:610-620` |
| 상태 초기화 | 다른 액션으로 변경하면 `auto_close=false` | `src/frontend/src/App.jsx:588-593` |
| 정책 저장 | `auto_run`의 마지막 option 필드에 `true/false` 저장 | `src/backend/api_server.py:716-725` |
| 역직렬화 | action이 `auto_run`이고 option이 true일 때만 `auto_close=true` | `src/backend/api_server.py:668-713` |
| 창 스냅샷 | 실행 전 `wmctrl -lpx`로 열린 창 목록을 기록 | `src/external_app.py:151-180` |
| 창 특정 | launcher PID 또는 파일명 매칭으로 새로 뜬 창을 4초 내 탐색 | `src/external_app.py:183-213` |
| 세션 추적 | 옵션이 켜진 실행만 launcher 프로세스+창 정보를 `processes`에 저장 | `src/external_app.py:216-226`, `396-398` |
| 1차 종료 | 추적된 `window_id`가 있으면 `wmctrl -ic`로 그 창만 닫기 시도 | `src/external_app.py:241-248` |
| 2차 종료 | 창 종료 실패 시 프로세스에 `terminate()`, 3초 내 미종료면 `kill()` | `src/external_app.py:250-255` |
| 폴백 종료 | 그래도 창이 안 닫히면 파일 경로 기반 `pkill -f` | `src/external_app.py:257-259` |
| 실행 시점 | 활성 문맥에서 이탈할 때 종료 함수 호출 | `src/external_app.py:402-406` |

발표용 설명:

> 자동 닫기는 별도 액션이 아니라 `auto_run`의 선택 옵션이다. 실행 시 열린 창 목록을 스냅샷해 두었다가, 새로 뜬 창을 프로세스 PID나 파일명으로 특정해 추적한다. 문맥 이탈 시에는 추적된 창을 `wmctrl`로 직접 닫는 것을 우선 시도하고, 창을 특정하지 못했을 때만 기존 방식대로 프로세스 종료(`terminate`→`kill`)와 파일 경로 기반 `pkill -f`로 폴백한다. `xdg-open`이 실제 뷰어에 실행을 위임하는 경우에도 창 단위 종료로 오작동 범위를 좁혔지만, `wmctrl` 미설치 환경에서는 여전히 이전 방식에 의존하는 best-effort 기능이다.

## 4. 체크리스트 3 — 정책 설정기 WEB UI

### 4.1 화면·컴포넌트·API·집행 단계

```text
[Context detectors]
  -> context_aggregator
  -> POSIX shared memory /caafs_context + semaphore /caafs_sema
  -> GET /api/context
  -> React SystemOverview + ContextDashboard (최초 + 10초 갱신)

[사용자 정책 설정]
  ServerFileBrowserModal -> GET /api/files
  PolicyTable            -> GET /api/policies
  PolicyForm             -> POST /api/policy
  수정 버튼               -> 선택 정책을 PolicyForm에 로드 후 POST upsert
  삭제 버튼               -> DELETE /api/policy
  Flask API              -> user.cafs.policy xattr 저장/삭제

[정책 집행]
  FUSE 데몬      -> deny / read_only / deny+hide
  external_app  -> auto_run / auto_close (전 문맥 AND 평가, GET /api/context 소비)
  show          -> 명시적 허용으로 부모 제한 탐색 중단
```

단계별 근거:

1. detector 데이터는 `Context` 공유 구조에 집계된다 (`include/caafs_struct.h:32-144`, `src/context_aggregator.c:37-263`, 변경 없음).
2. Flask는 공유 메모리를 세마포어로 보호해 읽고 JSON 문맥으로 변환한다 (`src/backend/api_server.py:86-271`, `290-295`, 변경 없음).
3. React는 `/api/context`를 처음 한 번, 이후 10초마다 조회하고 System Overview 요약 카드로도 표시한다 (`src/frontend/src/App.jsx:217`, `284-311`).
4. **`external_app.py`도 같은 `/api/context`를 HTTP로 소비한다** (`src/external_app.py:18`, `265-272`) — 이 항목은 2026-07-20 문서에 없던 신규 사실이다.
5. 서버 파일 브라우저는 `/api/files`를 사용하며 설정 root 밖 접근은 제한된다 (`src/frontend/src/App.jsx:645-866`; `src/backend/api_server.py:297-341`, `506-532`).
6. 폴더 정책 조회는 `/api/policies`를 사용하고 직속 파일들의 xattr을 파싱한다 (`src/frontend/src/App.jsx:131-149`; `src/backend/api_server.py:343-385`).
7. 정책 폼은 시간과 5개 문맥 범주, 액션과 옵션을 제출한다 (`src/frontend/src/App.jsx:459-644`).
8. 백엔드는 경로, action, rule ID와 중복을 검증하고 같은 파일·같은 ID는 upsert한다 (`src/backend/api_server.py:387-458`, `728-739`).
9. 정책은 `user.cafs.policy`에 newline 구분 문자열로 저장된다 (`src/backend/api_server.py:24-25`, `645-725`).
10. FUSE가 접근 시 xattr을 읽어 조건을 AND 평가한 뒤 접근 동작을 집행한다 (`src/fuse_passthrough.c:391-455`, `549-554`, `663-717`).
11. `auto_run`은 FUSE가 아니라 외부 앱이 별도로 집행하며, 이제 FUSE와 동일한 AND 조건 평가를 사용한다 (`src/external_app.py:39-408`).

### 4.2 기능별 동작 방식 표

| 사용자 기능 | 화면/컴포넌트 | 호출 API 또는 저장소 | 동작 방식 | 근거 |
|---|---|---|---|---|
| 문맥/정책 요약 보기 | `SystemOverview` | `GET /api/context`, 조회된 정책 수 | Wi-Fi/BT/장치/프로세스 개수와 정책 수를 카드로 표시 (신규) | `src/frontend/src/App.jsx:284-311` |
| 현재 문맥 보기 | `ContextDashboard` | `GET /api/context` | Wi-Fi, BT, gateway, device, process를 공유 메모리에서 읽어 카드로 표시 | `src/frontend/src/App.jsx:325-432`; `src/backend/api_server.py:157-271`, `290-295` |
| 문맥 새로고침 | `Header` | `GET /api/context` | 버튼 새로고침 및 10초 자동 갱신 | `src/frontend/src/App.jsx:217` |
| 숨긴 프로세스 보기 | Dashboard/PolicyForm 토글 | API context 결과 | 백엔드가 visible/hidden으로 분류한 프로세스를 UI에서 합쳐 표시 | `src/backend/api_server.py:241-256`, `573-643` |
| 스캔 폴더 선택 | `ServerFileBrowserModal` | `GET /api/files` | 허용 root 아래 디렉터리 탐색, 폴더를 정책 조회 root로 선택 | `src/frontend/src/App.jsx:645-866`; `src/backend/api_server.py:297-341` |
| 대상 파일 선택 | `PolicyForm` + `ServerFileBrowserModal` | `GET /api/files` | policy root 미지정 상태에서도 파일 브라우저를 열 수 있도록 개선됨 (`ed51d9c`) | `src/frontend/src/App.jsx:509-514`, `634` |
| 정책 ID 입력 | `PolicyForm` | `POST /api/policy` | 빈 ID 거부, 다른 파일과 같은 ID면 409, 같은 파일의 같은 ID면 수정 | `src/backend/api_server.py:426-458`, `728-739` |
| 시간 범위 설정 | `TimeRangeSelector` | xattr `start\|end` | 복수 범위를 쉼표로 저장, `X`는 미지정, 자정 횡단 범위 지원 | `src/frontend/src/App.jsx:1007-1112`; `src/fuse_passthrough.c:203-237` |
| Wi-Fi/BT/Process/Network/Device 조건 | `MultiContextSelector` | xattr 각 필드 | 감지값 복수 선택; FUSE와 external_app 양쪽에서 현재 문맥과 AND 비교 | `src/fuse_passthrough.c:239-331`; `src/external_app.py:290-321` |
| 액션 선택 | `PolicyForm` | `POST /api/policy` | 네 공식 액션 중 선택; API도 같은 집합 검증 | `src/frontend/src/App.jsx:585-598`; `src/backend/api_server.py:419-424` |
| deny 숨김 옵션 | `PolicyForm` checkbox | xattr 마지막 option | 접근 차단에 더해 `readdir` 목록에서 제외 | `src/frontend/src/App.jsx:599-609`; `src/fuse_passthrough.c:401-407`, `549-554` |
| 자동 닫기 옵션 | `PolicyForm` checkbox | xattr 마지막 option | auto_run 문맥 이탈 시 창 우선 종료, 폴백으로 프로세스 종료 | `src/frontend/src/App.jsx:610-620`; `src/external_app.py:229-262`, `402-406` |
| 정책 저장 | `PolicyForm` | `POST /api/policy` | 검증 후 기존 같은 ID를 교체하고 xattr에 newline 정책 blob 저장 | `src/frontend/src/App.jsx:151-173`; `src/backend/api_server.py:387-458` |
| 정책 조회 | `PolicyTable` | `GET /api/policies` | 선택 폴더 직속 파일의 xattr 정책을 행 단위 표시 | `src/frontend/src/App.jsx:131-149`, `867-1006`; `src/backend/api_server.py:343-385` |
| 정책 수정 | `PolicyTable` Edit | 폼 로드 후 `POST /api/policy` | 선택 행을 폼에 채우고 같은 ID로 저장해 upsert | `src/frontend/src/App.jsx:175-191`; `src/backend/api_server.py:440-458` |
| 정책 삭제 | `PolicyTable` Delete | `DELETE /api/policy` | rule ID만 제거하고 마지막 정책이면 xattr 제거 | `src/frontend/src/App.jsx:193-213`; `src/backend/api_server.py:460-497` |

### 4.3 발표용 WEB UI 결론

> 정책 설정기 WEB UI는 단순 입력 화면이 아니라 현재 시스템 문맥을 공유 메모리 기반 API에서 가져와 정책 조건 후보로 제시하고, 선택한 파일의 xattr에 정책을 저장하며, 저장된 정책의 조회·수정·삭제까지 제공하는 관리 도구다. 접근 제어 액션은 FUSE에서 집행하고 자동실행은 외부 앱에서 집행하도록 역할이 분리되어 있으며, 두 집행 경로가 이제 동일한 문맥 평가 로직(AND 조건)을 공유한다.

## 5. 발표 직전 확인용 점검표

### 문서로 완료된 항목

- [x] 공식 액션을 `deny`, `read_only`, `auto_run`, `show`로 명시했다.
- [x] 액션별 책임과 실제 실행 주체를 구분했다.
- [x] `deny`/`read_only` 우선순위와 `show`/정책 없음의 차이를 설명했다.
- [x] `hide`와 `auto_close`가 옵션임을 명시했다.
- [x] 네 액션이 MVP에는 충분하다는 조건부 최종 판단 문장을 작성했다.
- [x] 자동실행의 검색, 조건 판단(전 문맥 AND), 실행, 중복 방지, 재진입 흐름을 정리했다.
- [x] **9/10필드 정책과 자동실행 파서의 위치 불일치를 기록하고, 해결 여부를 재확인했다 (해결됨).**
- [x] 자동 닫기의 창 추적 우선 종료와 `terminate`/`kill`/`pkill -f` 폴백 순서를 설명했다.
- [x] WEB UI 컴포넌트, API, xattr, FUSE 집행 흐름을 단계별로 정리했다.
- [x] 사용자 기능별 동작 방식과 근거 파일을 표로 정리했다.

### 실제 환경에서 확인할 항목

- [x] ~~최신 10필드 `auto_run\|true` 정책을 WEB에서 저장한 뒤 자동 실행 레지스트리에 등록되는지 확인한다.~~ 단위 테스트로 검증됨(`test_latest_policy_format_registers_all_context_dimensions`). 실제 xattr 기반 e2e는 아래 항목에서 별도 확인.
- [ ] 시간 조건 진입 시 10초 이내에 대상 파일이 한 번만 열리는지 확인한다. (Ubuntu 실행 환경 필요)
- [ ] 같은 활성 구간에서 중복 실행되지 않고, 이탈 후 재진입하면 다시 열리는지 확인한다. (Ubuntu 실행 환경 필요)
- [ ] auto_close가 LibreOffice/Evince/Gedit 등 실제 시연 앱에서 대상 문서를 창 단위로 닫는지 확인한다. 시연 환경에 `wmctrl`이 설치되어 있는지 먼저 확인한다.
- [x] ~~Wi-Fi/BT/process/network/device 조건이 붙은 auto_run의 기대 동작을 요구사항으로 확정한다.~~ 전 문맥 AND 평가로 구현·검증 완료.
- [x] `show`를 같은 노드와 조상 노드의 제한 정책을 무효화하는 최우선 명시적 허용 예외로 확정했다.
- [x] ~~여러 정책이 동시에 일치할 때 현재의 첫 비허용 규칙 우선이 의도와 맞는지 확인한다.~~ **해결됨** — 작성 순서가 아니라 위험도 순위로 고른다 (2026-08-25 확인 — `show` 5 > `deny+hide`/`hide` 4 > `deny` 3 > `read_only` 2 > `auto_run` 1. hide 를 한 단계 올린 것은 결함 F-3 수정분이다). `policy_severity()`(`src/fuse_passthrough.c:444`)와 `evaluate_policy_node()`(`:477`, 선택 로직 `:556-586`). 노드 간에는 `resolve_policy()`(`:609`)가 가장 가까운 노드를 우선한다.
- [ ] CLI 설정기를 유지한다면 11필드 형식과 독립 `auto_close` 액션을 WEB/API와 통일한다. (미해결)
- [ ] `/api/policies`가 직속 파일만 조회하는 현재 범위가 요구사항과 맞는지 확인한다. (미해결)
- [ ] Ubuntu에서 한글 UI/로그 인코딩과 xattr 지원 파일시스템을 확인한다. (미해결)
- [ ] 죽은 코드 `legacy_context_monitor_thread`(`src/external_app.py:347`) 삭제 여부를 결정한다. (미해결)

## 6. 남은 위험과 우선순위

| 우선순위 | 확인 필요 항목 | 현재 근거 | 발표 전 최소 조치 |
|---|---|---|---|
| ~~P0~~ **해결** | 최신 정책의 `auto_run` 파싱 | `src/external_app.py:92-130`, 단위 테스트 통과 | 실제 Ubuntu 환경에서 xattr 기반 e2e 1건으로 재확인 권장 |
| ~~P0~~ **해결** | 자동실행이 시간 외 문맥을 무시 | `src/external_app.py:279-329`, 단위 테스트 통과 | 실제 문맥 변화(Wi-Fi 전환 등)로 시연 확인 권장 |
| P1 | auto_close 안정성 | 창 추적 우선 종료로 개선(`4530a4d`), 단 `wmctrl` 미설치·창 특정 실패 시 여전히 `pkill -f` best-effort | 실제 발표 앱 1~2개로 종료 범위 확인, `wmctrl` 설치 여부 사전 점검 |
| P1 | `show` 의미 | `POLICY_SHOW` override 구현 | 부모 제한을 무효화하는 명시적 허용으로 설명 |
| ~~P1~~ **해결** | 복수 정책 충돌 | 위험도 순위로 선택 — `policy_severity()`(`src/fuse_passthrough.c:444`), `evaluate_policy_node()`(`:556-586`). 노드 간에는 `resolve_policy()`(`:609`)가 가장 가까운 노드 우선 | 데모 시 우선순위 규칙(`show` > `deny+hide` > `deny` > `read_only` > `auto_run`)을 설명에 포함 |
| P2 | CLI/WEB 스키마 불일치 | CLI 11필드, WEB/API 9/10필드 (변경 없음) | 발표 경로를 WEB 설정기로 한정하거나 CLI를 legacy로 표시 |
| P2 | 정책 조회 비재귀 | `/api/policies`는 `os.listdir` 사용 (변경 없음) | 데모 대상 파일을 선택한 단일 폴더에 배치 |
| P2 | 죽은 코드 잔존 | `legacy_context_monitor_thread`가 미사용 상태로 남음 | 실수 재연결 방지를 위해 삭제 권장 (기능 영향 없음) |

## 7. 검증 기록

| 검증 | 결과 | 범위 |
|---|---|---|
| 코드 정적 대조 | 완료 (2026-07-28 재검증) | 프런트엔드 액션, API 허용 집합, 정책 직렬화, FUSE 평가, 자동실행 감시기(신규 파서/문맥 매칭/창 추적)를 상호 비교 |
| 문서 요구사항 대조 | 완료 | 세 개 체크리스트와 기능별 표, 발표용 결론, 확인 필요 항목을 최신 코드 기준으로 갱신 |
| Python 단위 테스트 | 통과 | `python -m unittest discover -s tests -v`: **20개 통과** (2026-07-20 기준 15개에서 자동실행 관련 5개 추가) |
| 기존 소스 변경 여부 | 변경 없음 | 이번 갱신도 문서 파일만 생성/수정 |
| 실제 FUSE 통합 테스트 | 미수행 | Windows 작업 환경이므로 Ubuntu의 FUSE, POSIX shared memory, xattr, `xdg-open`, `wmctrl` 연동은 별도 확인 필요 |

## 8. 한 문장 최종 보고

> **2026-07-20 체크리스트가 P0로 지적했던 자동실행 정책 파서 위치 불일치와 시간 외 문맥 미평가는 2026-07-22 커밋(`b4f05fc`, `4530a4d`)에서 해결되었고 단위 테스트가 15개에서 20개로 늘어 전부 통과한다. 발표에서는 네 액션이 MVP 범위에는 충분하며 자동실행 관련 핵심 리스크는 해소되었다고 설명하되, `show`의 명시적 의미와 auto_close의 실제 앱별 종료, 그리고 Ubuntu/FUSE/wmctrl 실행 환경 통합 검증은 여전히 남아 있다고 명시한다.**
