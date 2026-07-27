# FUSE 졸업 프로젝트 정책·액션·WEB UI 코드 기반 문서

> 최초 작성 기준: 2026-07-20 저장소의 실제 코드 정적 분석
> **갱신 기준: 2026-07-28, 커밋 `4530a4d`(2026-07-22, `Track auto-run windows for targeted close`)까지 반영**
> 범위: 액션 종류와 충분성, `auto_run`/자동 닫기, 정책 설정기 WEB UI와 API 흐름
> 원칙: 코드로 확인된 사실과 추가 확인이 필요한 내용을 분리한다.
> 체크리스트별 완료 현황과 발표용 요약은 `docs/FUSE_CHECKLIST_COMPLETION.md`를 함께 참고한다.
>
> **갱신 요약**: 2026-07-20 시점에 이 문서가 P0 결함으로 지적했던 두 가지 — ① 최신 9/10필드 `auto_run` 정책과 `external_app.py` 파서의 필드 위치 불일치, ② 자동실행 감시 루프가 시간 문맥만 평가하던 문제 — 는 `b4f05fc`(`Evaluate auto-run policies against all contexts`)와 `4530a4d`(`Track auto-run windows for targeted close`) 커밋에서 수정되었다. 관련 단위 테스트도 15개 → 20개로 늘었고 전부 통과한다(`python -m unittest discover -s tests -v`). `src/backend/api_server.py`, `src/context_aggregator.c`, `include/caafs_struct.h`, `tests/test_api_server.py`, `policy-manager/Policy_CLI/cli_configurator.py`는 이 기간 변경되지 않았으므로 해당 파일의 라인 참조는 원문 그대로 유효하다.

## 1. 요약 결론

현재 WEB UI와 백엔드 API가 공식적으로 허용하는 액션은 다음 네 가지다.

| 액션 | 사용자 관점 의미 | 실제 집행 주체 | 코드 기준 결과 |
|---|---|---|---|
| `deny` | 접근 차단 | FUSE 데몬 | 열기와 쓰기를 `EACCES`로 거부한다. `hide=true`이면 디렉터리 목록에서도 제외한다. |
| `read_only` | 읽기만 허용 | FUSE 데몬 | 쓰기 모드 열기와 실제 쓰기를 거부하고 읽기는 허용한다. |
| `auto_run` | 조건 진입 시 대상 파일 자동 열기 | Python 외부 앱 | 시간·Wi-Fi·BT·process·network·device **전 문맥을 AND로** 10초마다 검사하여 `xdg-open`을 실행한다. |
| `show` | 허용/표시 의도 | 별도 집행 없음 | FUSE 평가에서 차단 상태를 만들지 않아 결과적으로 기본 허용과 같다. |

판단 기준은 프런트엔드의 선택지 개수가 아니라 **파일시스템이 정책 조건 일치 시 구분해야 하는 권한 상태와 부가 동작**이다.

- **파일시스템 접근 제어의 핵심 상태는 세 단계로 커버된다.** `deny`는 접근 거부, `read_only`는 읽기 허용·쓰기 차단, `show`는 허용·표시 상태를 표현한다. 여기에 파일시스템 밖의 조건부 외부 실행을 `auto_run`이 담당한다.
- **서로 완전히 독립적인 네 가지 집행 동작은 아니다.** `show`는 현재 코드에서 별도 효과가 없는 기본 허용이며, `deny + hide`와 `auto_run + auto_close`는 독립 액션이 아니라 옵션 조합이다.
- **`hide`와 `auto_close` 때문에 액션 수를 늘릴 필요는 없다.** `hide`는 deny 상태에서 탐색 가능성만 더 제한하는 표시 옵션이고, `auto_close`는 auto_run으로 연 프로세스의 종료 시점을 정하는 생명주기 옵션이다. 둘 다 새로운 파일 권한 결과를 만들지 않는다.
- ~~**현 상태를 "동작까지 충분히 검증됨"이라고 결론 내리면 안 된다. 최신 WEB 정책은 9~10개 필드인데 `external_app.py`의 자동실행 파서는 8개 이상일 때 옛 필드 위치를 읽는다.**~~ **(해결됨, 2026-07-22)** `external_app.py`의 `ContextRegistry._parse_policy`가 4/6/7/8/9/10필드를 명시적으로 구분해 백엔드 직렬화 형식과 정확히 일치하도록 재작성되었다(`src/external_app.py:92-130`). 최신 9/10필드 `auto_run` 정책도 레지스트리에 정상 등록된다. 단위 테스트 `test_latest_policy_format_registers_all_context_dimensions`(`tests/test_external_app.py:72-92`)가 이를 검증한다.
- 자동실행 감시 루프도 더 이상 시간만 보지 않는다. `policy_matches_context()`(`src/external_app.py:279-329`)가 FUSE의 `evaluate_policy_line`(`src/fuse_passthrough.c:391-397`)과 동일한 AND 시맨틱으로 시간·Wi-Fi·BT·process·network·device를 모두 평가한다.
- 자동 닫기(`auto_close`)도 개선되었다. 이전에는 `xdg-open`을 실행한 launcher 프로세스에 `terminate`/`kill`을 시도하고 실패하면 파일 경로 기반 `pkill -f`만 사용했다. 이제는 `wmctrl`로 실제로 열린 X11 창을 launcher PID/파일명 기준으로 특정해 그 창만 닫는 것을 우선 시도하고(`src/external_app.py:151-226`), 창을 특정하지 못했을 때만 기존의 `terminate`→`kill`→`pkill -f` 경로로 폴백한다(`src/external_app.py:229-262`). 같은 파일 경로를 인자로 가진 무관한 프로세스까지 종료시킬 위험이 줄었다.
- CLI 설정기는 `auto_close`를 독립 액션으로 제공하고 11필드 정책을 생성한다. 이는 WEB/API의 4액션·9/10필드 형식과 여전히 불일치한다(변경 없음).

따라서 발표/보고서에는 **"파일시스템 접근 제어의 핵심 상태 공간은 네 액션으로 커버 가능하고, 자동실행의 파서 호환성과 비시간 문맥 평가는 2026-07-22 커밋으로 보완되었다. 다만 `show`의 의미(기본 허용 vs 명시적 override)는 여전히 미확정"**이라고 쓰는 것이 가장 정확하다.

## 2. 시스템 구성과 데이터 흐름

```text
각종 detector
  -> context_aggregator (공유 메모리 /caafs_context 갱신)
  -> Flask API GET /api/context
  -> React WEB UI (최초 조회 + 10초 주기 갱신)

React 정책 폼
  -> POST /api/policy
  -> 대상 파일의 user.cafs.policy xattr에 정책 문자열 저장
  -> FUSE 데몬이 파일 접근 시 문맥 조건 평가
     - deny / read_only / deny+hide 집행
  -> external_app.py가 마운트 경로를 10초마다 재스캔(refresh_registry)
     - auto_run 감지 시 시간+Wi-Fi+BT+process+network+device 전체 AND 평가 후 xdg-open
     - auto_close 옵션이면 문맥 이탈 시 wmctrl 창 종료 우선, 실패 시 terminate/kill/pkill 폴백
```

공유 문맥 구조에는 Wi-Fi, Bluetooth, 연결 Wi-Fi, gateway, device, process가 들어간다. 백엔드는 C 구조체와 호환되는 `ctypes.Structure`를 선언하고 POSIX 공유 메모리 `/caafs_context`와 세마포어 `/caafs_sema`를 통해 읽는다 (`src/backend/api_server.py:11-28`, `86-165`, `167-271`). 이 부분은 2026-07-20 이후 변경되지 않았다.

`external_app.py`는 더 이상 공유 메모리를 직접 읽지 않는다. `fetch_current_context()`가 Flask의 `GET /api/context`를 HTTP로 호출해 같은 JSON 문맥을 받아온다(`src/external_app.py:265-272`). 그 결과 FUSE가 공유 메모리에서 직접 보는 문맥과 external_app이 HTTP로 받는 문맥이 같은 소스(Flask 변환 결과)를 공유하게 된다.

FUSE 평가기는 시간, Wi-Fi, Bluetooth, process, network, device 조건을 모두 AND로 결합한다 (`src/fuse_passthrough.c:391-397`). 각 항목의 `X`는 조건 미지정으로 취급된다 (`src/fuse_passthrough.c:172-173`, `203-331`). 이 함수의 내용은 2026-07-20 이후 변경되지 않았다.

## 3. 액션 종류와 중복 분석

### 3.0 파일시스템 권한 모델에서 출발한 충분성 기준

액션의 충분성은 "UI에 몇 개가 보이는가"가 아니라, 정책이 일치했을 때 파일시스템이 구분해야 할 결과가 빠짐없이 표현되는가로 판단한다. 이 프로젝트의 목표 범위에서 필요한 상태 공간은 다음과 같다.

| 필요한 상태/차원 | 파일시스템 의미 | 대응 액션/옵션 | 코드 근거 |
|---|---|---|---|
| 접근 거부 | 대상 파일을 열거나 쓰지 못하게 함 | `deny` | `caf_open`이 `-EACCES`, `caf_write`도 거부 (`src/fuse_passthrough.c:663-672`, `709-717`) |
| 읽기 허용·쓰기 차단 | 내용을 읽을 수 있지만 수정하지 못하게 함 | `read_only` | 쓰기 모드 open과 write는 거부, read는 통과 (`src/fuse_passthrough.c:674-693`, `709-717`) |
| 허용·표시 | 접근과 디렉터리 노출을 허용 | `show` | 별도 제한 상태를 반환하지 않아 기본 허용 (`src/fuse_passthrough.c:401-413`) |
| 조건부 외부 실행 | 파일 권한과 별개로 조건 진입 시 파일을 기본 앱으로 엶 | `auto_run` | 외부 Python 앱이 전 문맥 AND 평가 후 `xdg-open` 실행 (`src/external_app.py:279-329`, `375-408`) |
| 탐색/표시 제한 | 접근 거부 대상이 목록에서도 보이지 않게 함 | `deny + hide` | `readdir`에서 항목 생략 (`src/fuse_passthrough.c:549-554`) |
| 실행 생명주기 관리 | 자동으로 연 프로세스를 조건 이탈 시 닫음 | `auto_run + auto_close` | 창 종료 우선, 실패 시 `terminate`/`kill`/`pkill` 폴백 (`src/external_app.py:229-262`, `402-406`) |

앞의 세 상태가 파일 권한 모델의 핵심이다. `auto_run`은 권한 상태가 아니라 문맥 기반 편의 기능이지만 프로젝트가 제공하는 정책 결과이므로 네 번째 액션으로 분리된다. 반면 `hide`와 `auto_close`는 각각 기존 액션의 표시 속성과 생명주기 속성을 바꾸므로 독립 액션으로 늘리는 것보다 옵션으로 두는 편이 상태 조합을 정확히 표현한다.

### 3.1 공식 액션 목록

WEB UI의 선택 목록은 `deny`, `read_only`, `auto_run`, `show`다 (`src/frontend/src/App.jsx:27`, `585-598`). 백엔드도 같은 집합만 허용하며 그 외 값은 HTTP 400 `invalid_action`으로 거부한다 (`src/backend/api_server.py:22-29`, `419-424`). 테스트도 `auto_close`와 legacy `hide`가 독립 액션이 아님을 확인한다 (`tests/test_api_server.py:48-71`, `81-124`).

### 3.2 액션별 실제 동작

#### `deny`

- 문맥이 일치하면 FUSE 평가 결과 2를 반환한다 (`src/fuse_passthrough.c:404-407`).
- `open`에서 외부 알림을 보내고 `-EACCES`를 반환한다 (`src/fuse_passthrough.c:663-672`).
- `write`에서도 다시 평가하여 물리적 쓰기를 거부한다 (`src/fuse_passthrough.c:709-717`).
- WEB UI에서만 보이는 `hide` 체크박스는 독립 액션이 아니라 `deny`의 옵션이다 (`src/frontend/src/App.jsx:599-609`). 백엔드는 이를 10번째 필드 `true/false`로 직렬화한다 (`src/backend/api_server.py:716-725`).
- `hide=true`이면 평가 결과 4가 되고 `readdir`에서 해당 항목을 건너뛰므로 목록에 나타나지 않는다 (`src/fuse_passthrough.c:404-407`, `549-554`).

#### `read_only`

- 문맥이 일치하면 평가 결과 3을 반환한다 (`src/fuse_passthrough.c:408-410`).
- 읽기 전용 플래그가 아닌 `open` 요청을 거부하고, `write`에서도 거부한다 (`src/fuse_passthrough.c:674-682`, `709-717`).
- 읽기 경로 자체는 통과한다 (`src/fuse_passthrough.c:684-693`, `caf_read`는 `695-707`).

#### `auto_run`

- FUSE 접근 평가기는 `auto_run`을 별도 차단 상태로 처리하지 않는다. `deny`, `read_only`, legacy `hide`가 아니면 0(허용)을 반환한다 (`src/fuse_passthrough.c:401-413`).
- 실제 자동실행은 별도 Python 프로세스(`external_app.py`)가 담당한다. `ContextRegistry.refresh_registry()`가 마운트 경로(`CAAFS_DATA_ROOT`, 기본 `/tmp/fuse_root`)를 10초마다 재귀 재스캔해 `user.cafs.policy`를 읽고, `action == "auto_run"`인 규칙만 `파일경로#rule_id` 키로 레지스트리에 넣는다 (`src/external_app.py:47-90`). 스캔에서 사라진 규칙은 자동으로 제거되고, 그 규칙이 실행 중이었다면 종료도 함께 처리된다 (`src/external_app.py:60-64`).
- `_parse_policy`는 백엔드 직렬화 형식과 동일하게 4/6/7/8/9/10필드를 명시적으로 구분해 파싱한다 (`src/external_app.py:92-130`). 9필드(`rule_id|start|end|wifi|bt|process|network|device|action`)와 10필드(옵션 포함)를 정확한 위치에서 읽으므로, 과거 지적되었던 필드 위치 불일치는 해소되었다.
- 감시 루프(`context_monitor_thread`, `src/external_app.py:375-408`)는 매 주기 `refresh_registry()`로 정책을 다시 스캔하고, Flask `GET /api/context`에서 받은 문맥으로 `policy_matches_context()`를 호출해 시간·Wi-Fi·BT·process·network·device를 모두 AND로 평가한다 (`src/external_app.py:279-329`). 조건이 활성 상태로 바뀐 최초 진입에 한해 `xdg-open <file>`을 실행한다 (`open_auto_run_session`, `src/external_app.py:216-226`).
- **참고**: 이전 버전의 시간 전용 감시 루프(`legacy_context_monitor_thread`, `src/external_app.py:333-370`)는 코드에 그대로 남아 있지만 `main()`은 이를 호출하지 않고 새 `context_monitor_thread`만 스레드로 기동한다 (`src/external_app.py:465-470`). 즉 현재는 죽은 코드(dead code)이며, 실수로 다시 참조되지 않도록 정리가 필요하다.

#### `show`

- UI/API에는 유효 액션으로 존재하지만 FUSE 평가 함수에는 `show` 분기가 없다 (`src/backend/api_server.py:28`, `src/fuse_passthrough.c:401-413`).
- 따라서 현재 구현에서 `show`는 **별도 동작을 수행하는 액션이 아니라 평가 결과 0, 즉 기본 허용**이다. (변경 없음)
- CLI 설명은 상위 폴더의 deny 예외처럼 표현하지만 (`policy-manager/Policy_CLI/cli_configurator.py:647-650`), 현재 FUSE 코드는 접근 대상 파일 자신의 xattr만 읽으며 (`src/fuse_passthrough.c:421-427`) 부모 정책 우선순위나 `show` override 로직은 확인되지 않는다. (변경 없음)

### 3.3 겹치는 부분

| 비교 | 파일시스템 의미 기준 분석 | 액션 수 판단 |
|---|---|---|
| `deny` vs `read_only` | 둘 다 쓰기를 막지만 읽기 권한이 다르다. `deny`는 open 자체를 차단하고 `read_only`는 읽기 경로를 유지한다. | 서로 다른 권한 상태이므로 둘 다 필요 |
| `deny` vs `hide` | `deny`는 접근 권한, `hide`는 `readdir` 탐색 결과를 제어한다. hide만으로 새로운 읽기/쓰기 권한 상태가 생기지 않는다. | `hide`는 deny의 표시·탐색 차단 옵션이면 충분 |
| `show` vs 정책 없음 | 현재 구현에서는 둘 다 제한 상태 0으로 귀결되어 접근과 표시가 허용된다. show가 deny를 이기는 override라는 코드는 없다. | 현재는 중복이나, 명시적 허용 의도를 정책에 기록하는 이름으로 유지 가능 |
| `auto_run` vs 접근 제어 | `auto_run`은 read/write 권한을 바꾸지 않고 외부 앱을 실행한다. FUSE 평가에서는 허용으로 통과하고 Python 프로그램이 별도 집행한다. | 권한 상태와 직교하는 부가 기능이므로 별도 액션이 적절 |
| `auto_run` vs `auto_close` | 실행 시작은 auto_run의 책임이고, auto_close는 조건 이탈 시 해당 실행(가능하면 실제 창 단위)을 정리한다. | `auto_close`는 생명주기 옵션이면 충분 |

### 3.4 네 가지로 충분한가

파일시스템 접근 제어 상태를 `접근 불가`, `읽기 전용`, `허용·표시`로 나누면 `deny`, `read_only`, `show`가 이를 커버한다. 프로젝트 고유의 문맥 기반 부가 기능인 `조건부 외부 실행`은 `auto_run`이 담당한다. 따라서 **현재 목표 범위의 핵심 상태 공간은 네 액션으로 커버 가능하며, 단순히 액션 수가 적다는 이유로 더 추가할 필요는 없다.**

특히 `hide`를 다섯 번째 액션으로 만들면 "차단하면서 숨김"이라는 결합 상태를 별도 이름으로 중복 정의하게 된다. 현재처럼 `deny`의 옵션으로 두면 접근 권한과 탐색 노출을 독립적으로 설명할 수 있다. 마찬가지로 `auto_close`는 새 권한 결과가 아니라 `auto_run`의 종료 정책이므로 옵션이 적절하다.

다만 제품 모델을 더 엄밀하게 만들 때는 다음 두 선택지 중 하나가 필요하다.

1. `show`를 유지하려면 부모/복수 정책보다 우선하는 명시적 허용 semantics와 우선순위 규칙을 구현·문서화한다.
2. 그러한 override가 목표가 아니라면 `show`는 정책 없음과 중복이므로 공식 액션에서 제거하거나 "no-op allow"임을 명시한다.

현재 코드에는 복수 정책 중 첫 번째 비허용 결과를 즉시 반환하는 동작만 있다 (`src/fuse_passthrough.c:445-453`, 이 범위는 변경되지 않았다). `show` 우선순위가 없으므로 복수 정책 충돌 규칙도 추가 정의가 필요하다.

최종 결론은 다음과 같다.

> **파일시스템 접근 제어의 핵심 상태 공간은 `deny`, `read_only`, `show`와 부가 실행 액션 `auto_run`의 네 가지로 커버 가능하다. `hide`와 `auto_close`는 새로운 권한 상태가 아니라 각각 표시·탐색 제한과 실행 생명주기를 조정하는 옵션이므로 액션 수를 늘릴 근거가 되지 않는다. `auto_run`의 정책 파서 호환성과 비시간 문맥 평가는 2026-07-22 커밋으로 보완되었다. 다만 구현 검증 관점에서는 `show`가 단순 기본 허용인지 명시적 override인지 의미를 여전히 확정해야 한다.**

### 3.5 발표용 1분 설명

> 액션이 충분한지는 프론트 화면의 버튼 수가 아니라 파일시스템이 표현해야 할 권한 상태를 기준으로 판단했습니다. 파일에 대해 필요한 핵심 상태는 첫째 접근 자체를 막는 상태, 둘째 읽기는 허용하지만 쓰기는 막는 상태, 셋째 정상적으로 접근하고 목록에 표시하는 상태입니다. 현재 `deny`, `read_only`, `show`가 이 세 상태를 각각 담당합니다. 여기에 CAAFS의 문맥 인식 특징인 조건부 외부 실행을 `auto_run`이 별도 부가 기능으로 담당하므로 네 액션이면 현재 목표 범위를 커버할 수 있습니다. `hide`는 새로운 권한이 아니라 deny된 파일을 디렉터리 목록에서도 감추는 탐색 옵션이고, `auto_close`는 auto_run으로 연 프로그램을 문맥 이탈 때 정리하는 생명주기 옵션이라 액션을 추가할 필요가 없습니다. `auto_run`은 이제 FUSE와 동일하게 시간·Wi-Fi·BT·프로세스·네트워크·장치 문맥을 모두 AND로 평가하고, 자동 닫기도 실제 창을 우선 종료하도록 개선되었습니다. 다만 `show`는 여전히 코드상 정책 없음과 같은 기본 허용이라 이 부분은 요구사항 확정이 필요합니다.

## 4. 자동실행과 자동 닫기

### 4.1 자동실행은 언제 동작하는가

`external_app.py`가 실행 중이어야 하며, 다음 조건을 모두 만족해야 한다.

1. 대상이 설정된 마운트 경로 아래에 있다 (`ContextRegistry.mount_point`; `src/external_app.py:39-51`).
2. 대상 파일의 `user.cafs.policy`에서 액션이 `auto_run`으로 인식된다 (`src/external_app.py:52-90`, `92-130`).
3. Flask `GET /api/context`가 반환한 현재 문맥에서 시간·Wi-Fi·BT·process·network·device가 정책 조건과 **모두** 일치한다. 시간은 `X`이면 항상 활성, 시작 ≤ 종료이면 일반 범위, 시작 > 종료이면 자정을 넘는 범위로 평가하고, 나머지 항목은 미지정(`X`)이면 통과, 지정되어 있으면 현재 값과 교집합이 있어야 통과한다 (`src/external_app.py:279-329`).
4. 같은 `파일#rule_id`가 현재 활성 구간에서 아직 실행되지 않았다 (`src/external_app.py:390`).

조건 진입 시 `open_auto_run_session()`이 `xdg-open <file>`을 실행하고, `auto_close` 옵션이 켜져 있으면 `wmctrl`로 새로 뜬 창을 추적한다 (`src/external_app.py:216-226`). 감시 주기는 10초이며 매 주기마다 `refresh_registry()`로 정책도 다시 스캔한다 (`src/external_app.py:375-408`). 문맥에서 나가면 triggered 상태를 해제하므로 다음 진입 때 다시 실행할 수 있다 (`src/external_app.py:402-406`).

> **변경 이력**: 2026-07-20 시점에는 "현재 자동실행 감시가 실제로 평가하는 문맥은 시간뿐이다"라는 결함이 있었다. `b4f05fc`(`Evaluate auto-run policies against all contexts`) 커밋에서 `policy_matches_context()`가 도입되어 이 문제가 해소되었다. FUSE 접근 제어와 자동실행 양쪽이 이제 동일한 AND 시맨틱을 사용한다. 단위 테스트 `test_all_configured_dimensions_must_match`(`tests/test_external_app.py:95-120`)가 이를 검증한다.

### 4.2 자동 닫기 옵션

- WEB UI에서 Action이 `auto_run`일 때만 "문맥 이탈 시 자동으로 닫기" 체크박스가 나타난다. 다른 액션으로 바꾸면 값은 `false`로 초기화된다 (`src/frontend/src/App.jsx:585-598`, `610-620`).
- 백엔드는 `auto_run` 정책에 한해서 10번째 옵션 필드에 `true/false`를 저장하고, 역직렬화 때 이를 `auto_close`로 복원한다 (`src/backend/api_server.py:668-725`, 변경 없음).
- 실행 시 옵션이 켜져 있으면 `list_open_windows()`로 실행 전 창 목록을 스냅샷하고, launcher 프로세스를 띄운 뒤 `find_opened_window()`로 새로 뜬 창을 파일명/PID 기준으로 특정해 세션 정보(`window_id`, `window_class`, `window_title`)를 함께 추적한다 (`src/external_app.py:151-226`).
- 문맥 이탈 시 `close_auto_run_process()`가 다음 순서로 종료를 시도한다: ① 추적된 `window_id`가 있으면 `wmctrl -ic <window_id>`로 그 창만 닫는다. ② 창 종료에 성공하지 못했으면 launcher 프로세스에 `terminate()`, 3초 내 미종료 시 `kill()`을 수행한다. ③ 그래도 창이 닫히지 않았다면 파일 경로 기반 `pkill -f <file_path>`로 폴백한다 (`src/external_app.py:229-262`).
- `wmctrl`이 설치되어 있지 않은 환경(`shutil.which("wmctrl")`이 `None`)에서는 창 추적 단계를 건너뛰고 기존의 프로세스 종료 경로만 사용한다 (`src/external_app.py:151-153`, `183-185`, `241`).

> **변경 이력**: 2026-07-20 시점에는 창을 구분하지 않고 launcher 프로세스 종료 후 파일 경로 기반 `pkill -f`만 폴백으로 사용했다. `xdg-open`이 실제 뷰어에 문서를 위임하고 launcher 자신은 즉시 종료되는 흔한 구조에서는 `pkill -f`가 유일한 종료 수단이었고, 같은 경로를 인자로 가진 무관한 프로세스에도 영향을 줄 위험이 있었다. `4530a4d`(`Track auto-run windows for targeted close`) 커밋 이후에는 창 단위 종료가 우선이라 이 위험이 줄었지만, `wmctrl` 미설치 환경이나 창을 특정하지 못하는 경우(동일 파일명의 창이 여럿, headless/Wayland 등)에는 여전히 `pkill -f` 폴백에 의존한다. 단위 테스트 `test_close_prefers_tracked_window_without_pkill`(`tests/test_external_app.py:156-182`)이 창 종료 우선 경로를 검증한다.

자동 닫기는 여전히 best-effort다. Wayland 등 `wmctrl`이 동작하지 않는 환경, 또는 `find_opened_window()`가 4초 타임아웃 내에 창을 특정하지 못하는 경우(같은 파일명 창이 동시에 여럿 뜨는 등)에는 기존과 같은 `pkill -f` 폴백으로 되돌아간다. 시연 전 대상 앱별 동작 확인이 여전히 필요하다.

### 4.3 자동실행 관련 확인 필요/결함 후보

1. ~~**최신 9/10필드 정책 파싱 위치 불일치**~~ **(해결됨, 2026-07-22)** `external_app.py`가 백엔드와 동일한 필드 위치로 9/10필드 정책을 파싱한다(`src/external_app.py:92-130`). `tests/test_external_app.py:72-92`가 검증한다.
2. ~~**비시간 문맥 미평가**~~ **(해결됨, 2026-07-22)** `policy_matches_context()`가 Wi-Fi/BT/process/network/device를 모두 평가한다(`src/external_app.py:279-329`). `tests/test_external_app.py:95-120`이 검증한다.
3. **CLI 형식 불일치 (변경 없음)** CLI는 `auto_close`를 독립 액션으로 제시하고 11필드 문자열을 만든다 (`policy-manager/Policy_CLI/cli_configurator.py:628-668`). WEB/API와 FUSE 파서는 최대 10필드 중심이어서 상호 운용을 확인해야 한다.
4. **신규: 죽은 코드 `legacy_context_monitor_thread`** 시간만 평가하던 옛 감시 루프가 코드에 남아 있으나(`src/external_app.py:333-370`) 더 이상 호출되지 않는다(`src/external_app.py:465-470`). 기능상 위험은 없지만, 실수로 다시 연결되면 문맥 평가가 시간으로 퇴행하므로 삭제를 권장한다.
5. **신규: auto_close 창 특정 실패 시 여전히 `pkill -f` 의존** `wmctrl` 미설치 환경이나 동일 파일명 창이 여럿인 경우 창 단위 종료를 하지 못하고 기존 폴백으로 돌아간다(`src/external_app.py:183-213`, `241`). 실제 시연 환경에서 `wmctrl` 설치 여부를 확인해야 한다.
6. **단위 테스트로 커버되었지만 실제 FUSE/xdg-open 통합은 미확인** 정적 분석과 Python 단위 테스트(20개 통과)만으로는 Ubuntu 실행 환경에서 실제 xattr, 공유 메모리, `xdg-open`, `wmctrl` 연동까지 보장하지 않는다.

## 5. 정책 설정기 WEB UI 문서

### 5.1 화면 구성

React 앱은 크게 네 영역으로 구성된다 (`src/frontend/src/App.jsx:220-256`).

1. **System Overview**: Wi-Fi/Bluetooth/장치/프로세스 감지 개수와 조회된 정책 수를 요약 카드로 보여준다 (`SystemOverview`, `src/frontend/src/App.jsx:284-311`, 2026-07-22 `Redesign policy dashboard layout` 커밋에서 신규 추가).
2. **Context Dashboard**: 현재 Wi-Fi, Bluetooth, gateway/network, device, process 정보를 카드 형태로 표시한다 (`ContextDashboard`, `src/frontend/src/App.jsx:325-432`).
3. **정책 주입/수정 폼**: 대상 파일, 정책 ID, 시간 범위, 다중 문맥 조건, 액션과 옵션을 선택한다 (`PolicyForm`, `src/frontend/src/App.jsx:459-644`).
4. **정책 목록 테이블**: 스캔 폴더 아래 파일들의 정책을 조회하고 각 규칙을 수정 폼으로 불러오거나 삭제한다 (`PolicyTable`, `src/frontend/src/App.jsx:867-1006`).

프런트엔드는 `http://localhost:5000/api`를 고정 API base로 사용한다 (`src/frontend/src/App.jsx:26`, `97`). 문맥은 화면 진입 즉시 한 번 조회한 뒤 10초마다 갱신한다 (`src/frontend/src/App.jsx:217`, 원래 로직은 변경 없음, 라인만 이동).

> **변경 이력**: `202d08a`(`Redesign policy dashboard layout`)와 `ed51d9c`(`Fix policy file selection button`) 커밋으로 대시보드 레이아웃이 재구성되고 System Overview 요약 카드가 추가되었다. 정책 폼의 대상 파일 선택 버튼도 `policyRoot`가 비어 있어도 파일 브라우저를 열 수 있도록 `disabled` 제약이 제거되었다(`src/frontend/src/App.jsx:509-514`, `634`). 정책 로직(액션 집합, xattr 직렬화, API 호출)에는 영향이 없는 UI/UX 변경이다.

### 5.2 정책 설정 흐름

1. 사용자가 정책 목록 영역의 서버 폴더 브라우저에서 스캔 폴더를 선택한다.
2. WEB UI가 `GET /api/files?path=...`로 서버 파일/폴더를 탐색한다 (`src/frontend/src/App.jsx:645-866`). 백엔드는 `CAAFS_FILE_ROOT` 또는 기본 `/tmp/fuse_mount` 아래로 접근을 제한한다 (`src/backend/api_server.py:26-27`, `297-341`, `506-532`, 변경 없음).
3. 선택한 폴더를 `GET /api/policies?path=...`로 조회한다 (`src/frontend/src/App.jsx:131-149`, 변경 없음). 백엔드는 해당 디렉터리의 **직속 파일만** 순회하여 `user.cafs.policy`를 읽고 한 파일의 여러 줄 정책을 각각 반환한다 (`src/backend/api_server.py:343-385`, 변경 없음).
4. 정책 폼에서 대상 파일과 정책 ID를 지정한다. 시간, Wi-Fi, BT, process, network, device는 복수 선택 가능하며 쉼표로 직렬화된다 (`src/frontend/src/App.jsx:30-37`, 변경 없음). 미지정 값은 `X`다.
5. Action을 고르고, `deny`이면 숨김 옵션, `auto_run`이면 자동 닫기 옵션을 선택한다 (`src/frontend/src/App.jsx:585-620`).
6. 저장 시 `POST /api/policy`로 폼과 `policy_root`를 보낸다 (`src/frontend/src/App.jsx:151-167`, 변경 없음).
7. 백엔드는 대상 파일 존재, root 내부 경로, 액션, 비어 있지 않은 rule ID를 검증한다 (`src/backend/api_server.py:387-430`). 같은 root의 다른 파일에 같은 rule ID가 있으면 409로 거부한다 (`src/backend/api_server.py:431-438`, `728-739`).
8. 같은 파일·같은 rule ID이면 기존 규칙을 제거하고 새 규칙을 추가하므로 수정(upsert)으로 동작한다. 결과는 newline으로 합쳐 `user.cafs.policy` xattr에 저장한다 (`src/backend/api_server.py:440-458`, `645-665`).
9. 수정 버튼은 선택 정책을 폼에 채우고, 삭제 버튼은 `DELETE /api/policy`에 파일과 rule ID를 보내 해당 규칙만 제거한다. 마지막 규칙이면 xattr 자체를 제거한다 (`src/frontend/src/App.jsx:175-213`, `src/backend/api_server.py:460-497`).

이 흐름은 `src/backend/api_server.py`가 변경되지 않았으므로 2026-07-20 원문과 동일하다. 라인 번호가 이동한 것은 `src/frontend/src/App.jsx`(대시보드 재설계로 삽입된 코드 위) 항목뿐이다.

### 5.3 API 요약

변경 없음. `src/backend/api_server.py`가 이 기간 수정되지 않았다.

| API | 역할 | 주요 결과/검증 |
|---|---|---|
| `GET /api/context` | 공유 메모리의 현재 문맥 조회 | daemon/공유 메모리가 없으면 500 |
| `GET /api/files?path=` | 서버 파일 브라우저 | 설정 root 밖 경로는 403, 숨김 이름 제외 |
| `GET /api/policies?path=` | 폴더 직속 파일의 정책 조회 | xattr 없는 파일은 제외, 여러 줄 정책 지원 |
| `POST /api/policy` | 규칙 추가 또는 같은 ID 수정 | root 경계, 액션, rule ID, 다른 파일의 ID 중복 검사 |
| `DELETE /api/policy` | 특정 규칙 또는 전체 xattr 삭제 | rule ID가 있으면 그 규칙만 삭제 |

이제 `external_app.py`도 이 중 `GET /api/context`를 소비하는 클라이언트가 되었다(`src/external_app.py:18`, `265-272`). 이전에는 공유 메모리를 직접 읽었는지 여부가 문서에 명시되지 않았으나, 현재 코드 기준으로는 Flask API를 경유하는 것으로 통일되어 있다.

### 5.4 정책 문자열 형식

변경 없음, `src/backend/api_server.py:668-725` 기준.

```text
rule_id|start|end|wifi|bt|process|network|device|action[|option]
```

- 복수 시간/문맥 값은 쉼표로 연결한다.
- 조건 미지정은 `X`다.
- 한 파일의 복수 정책은 newline으로 구분한다.
- `option`은 action에 따라 의미가 달라진다.
  - `deny|true`: 목록에서도 숨김
  - `auto_run|true`: 문맥 이탈 시 자동 닫기
- 파서는 호환을 위해 4, 6, 7, 8, 9, 10필드 형식을 받아들인다 (`src/backend/api_server.py:668-713`). legacy `hide` 액션은 `deny + hide`로 정규화한다 (`src/backend/api_server.py:700-712`).
- **`external_app.py`의 파서(`src/external_app.py:92-130`)가 이제 이 형식과 정확히 동일한 필드 위치 규칙을 사용한다.** FUSE 쪽 `evaluate_policy_line`(`src/fuse_passthrough.c:333-414`)도 이미 이 형식을 올바르게 처리하고 있었으므로(2026-07-20 이전부터), 이제 세 소비자(FUSE/Flask/external_app) 모두 같은 필드 위치 규칙에 합의한 상태다.

## 6. 코드 근거 파일 지도

| 영역 | 파일 | 핵심 위치 | 비고 |
|---|---|---|---|
| WEB 액션/상태/API 호출 | `src/frontend/src/App.jsx` | `26-27`, `57-219` | 대부분 변경 없음 |
| System Overview 요약 카드 | `src/frontend/src/App.jsx` | `284-311` | 신규 (2026-07-22) |
| 문맥 대시보드 | `src/frontend/src/App.jsx` | `325-432` | 레이아웃 재설계, 라인 이동 |
| 정책 폼/옵션 | `src/frontend/src/App.jsx` | `459-644`, action select `585-598`, hide `599-609`, auto_close `610-620` | 라인 이동 |
| 서버 파일 브라우저 | `src/frontend/src/App.jsx` | `645-866` | 라인 이동 |
| 정책 목록/수정/삭제 | `src/frontend/src/App.jsx` | `867-1006` | 라인 이동 |
| Flask API/검증/xattr | `src/backend/api_server.py` | `274-499` | 변경 없음 |
| 공유 메모리 문맥 변환 | `src/backend/api_server.py` | `86-271` | 변경 없음 |
| 정책 parse/format | `src/backend/api_server.py` | `645-746` | 변경 없음 |
| FUSE 문맥 평가 | `src/fuse_passthrough.c` | `172-414` | 내용 변경 없음(라인도 동일) |
| FUSE 초기화(마운트 디렉터리 생성 강화) | `src/fuse_passthrough.c` | `caf_init`, mkdir 실패 처리 추가 | 신규 (2026-07-22) |
| FUSE 숨김/접근/쓰기 집행 | `src/fuse_passthrough.c` | readdir `536-565`(hide skip `549-554`), open `663-693`, write `709-717` | `caf_init` 변경으로 +5라인 이동 |
| 자동실행 레지스트리/파서 | `src/external_app.py` | `39-130` | 전면 재작성 (2026-07-22) |
| 문맥 매칭(AND 평가) | `src/external_app.py` | `265-329` | 신규 |
| 창 추적 기반 auto_close | `src/external_app.py` | `151-262` | 신규 |
| 감시 스레드 | `src/external_app.py` | `context_monitor_thread` `375-408`; 죽은 코드 `legacy_context_monitor_thread` `333-370` | 신규 루프 + 미사용 구코드 잔존 |
| 외부 경고 팝업 | `src/external_app.py` | `440-460` | 라인 이동, 로직 변경 없음 |
| 문맥 집계 공유 메모리 | `src/context_aggregator.c` | `37-263`, `372-373` | 변경 없음 |
| 공용 Context 구조체 | `include/caafs_struct.h` | `32-144` | 변경 없음 |
| WEB/API 테스트 | `tests/test_api_server.py` | `48-175` | 변경 없음 |
| 자동실행 테스트 | `tests/test_external_app.py` | `28-91`(레지스트리/파서), `94-131`(문맥 매칭), `133-182`(창 추적) | 108줄 신규 추가 |
| 구형 CLI 설정기 | `policy-manager/Policy_CLI/cli_configurator.py` | `340-688`, 특히 `628-668` | 변경 없음 |
| 통합 빌드/실행 절차 | `test.sh` | `1-끝` | `external_app.py`를 실행 파이프라인에 명시적으로 포함, `ext_helper` 실행 단계 제거 |

## 7. 확인 필요 목록

아래 항목은 코드만으로 완료를 주장하지 않고 실행 환경에서 확인해야 한다.

- [x] ~~WEB UI가 생성한 최신 10필드 `auto_run` 정책을 `external_app.py`가 실제 등록·실행하는지 확인한다.~~ 단위 테스트로 해결 확인(`tests/test_external_app.py:72-92`). 다만 실제 Ubuntu 환경에서 xattr 기반 e2e는 별도 확인 권장.
- [x] ~~Wi-Fi/BT/process/network/device 조건을 둔 `auto_run`이 시간 외 문맥도 평가해야 하는지 요구사항을 확정한다.~~ 이제 전 문맥을 AND로 평가하도록 구현·검증됨(`tests/test_external_app.py:95-120`).
- [ ] `show`가 단순 허용인지, 부모/다른 deny 규칙을 이기는 명시적 override인지 요구사항을 확정한다. 후자라면 현재 구현 근거가 없다. (미해결)
- [ ] 한 파일에 여러 정책이 동시에 일치할 때 "첫 번째 차단/읽기 전용 규칙 우선"이 의도한 충돌 정책인지 확인한다. (미해결)
- [ ] `auto_close`가 실제 시연 대상 앱(문서 뷰어, 편집기 등)에서 창 단위로 안정적으로 닫히는지, `wmctrl`이 시연 환경에 설치되어 있는지 확인한다. (부분 개선, 실제 환경 검증 필요)
- [ ] CLI 설정기를 계속 지원할지 결정한다. 지원한다면 액션 목록과 정책 스키마를 WEB/API와 통일해야 한다. (미해결)
- [ ] `GET /api/policies`가 재귀 검색이 아니라 직속 파일만 조회하는 것이 UI의 "정책 root" 기대와 맞는지 확인한다. (미해결)
- [ ] 소스의 일부 한글 문자열이 현재 파일 인코딩에서 깨져 보인다. 실제 Ubuntu 실행 화면에서도 깨지는지 확인한다. (미해결, 단 `1b822a5`/`6a86f01`에서 detector 소스 인코딩은 별도로 수정됨)
- [ ] `legacy_context_monitor_thread` 죽은 코드를 삭제할지 결정한다. (신규)

## 8. 발표/보고서용 짧은 설명

> CAAFS 정책은 시간, Wi-Fi, Bluetooth, 실행 프로세스, 네트워크, 장치 문맥을 조합하고, 조건이 만족되면 `deny`, `read_only`, `auto_run`, `show` 중 하나의 액션을 적용한다. `deny`는 접근을 차단하며 선택적으로 파일 목록에서도 숨길 수 있고, `read_only`는 읽기만 허용한다. `auto_run`은 문맥 진입 시 파일을 기본 앱으로 열며, 이제 FUSE 접근 제어와 동일하게 시간·Wi-Fi·BT·프로세스·네트워크·장치를 모두 평가한다. 자동 닫기 옵션을 켜면 실제로 열린 창을 우선 종료하고, 창을 특정하지 못하면 프로세스 종료로 폴백한다. `show`는 현재 구현에서는 별도 집행 없이 기본 허용으로 동작한다. WEB 정책 설정기는 실시간 문맥을 공유 메모리 기반 API에서 조회하고, 선택한 조건과 액션을 대상 파일의 `user.cafs.policy` 확장 속성에 저장한다.

> 네 가지 액션은 졸업 프로젝트의 MVP 기능 범위를 설명하기에는 충분하다. 최신 정책 형식과 자동실행 파서의 호환, 자동실행의 비시간 문맥 평가는 2026-07-22 커밋으로 보완되어 단위 테스트(20개)로 검증됐다. 남은 항목은 `show`의 명시적 예외 의미, CLI/WEB 스키마 통일, 그리고 실제 Ubuntu/FUSE/wmctrl 통합 환경에서의 최종 확인이다.
