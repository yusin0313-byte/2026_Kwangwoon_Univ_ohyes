# `feat/filesystem-enhancements` 작업 정리

> 대상 브랜치: `feat/filesystem-enhancements` (`origin/feat/filesystem-enhancements`)
> 비교 기준: `origin/feat/integrated`와의 공통 조상 `acf0bc85e099c5415a026535a36660bf221aa5cb`
> 브랜치 HEAD: `7db4236a79cc138fa3d950d8ef7295b7cb7bd58b` — 2026-08-25

## 요약

이 브랜치는 문맥 기반 파일 정책의 적용 기준을 **정책 전체 단위**로 선택할 수 있게 고도화했다. 기존의 "모든 조건이 일치할 때 정책 적용" 방식은 유지하면서, 조건 중 하나라도 만족하지 않을 때 적용하는 전체 불일치(`mismatch`) 모드를 추가한 것이 핵심이다.

- 문맥 조건은 긍정 조건으로만 설정한다.
- 정책 전체를 `mismatch` 모드로 설정해, 구성된 조건 중 하나라도 만족하지 않으면 정책이 적용되도록 지원한다.

`origin/feat/integrated..feat/filesystem-enhancements` 비교 결과, 확정된 브랜치 전용 커밋은 4개다.

| 날짜 | 커밋 | 작업 |
| --- | --- | --- |
| 2026-08-23 | `d407159` | 부정 문맥 조건 검증 및 평가 지원 |
| 2026-08-23 | `a12f9a2` | `_DEFAULT_SOURCE` 정의 위치 수정 |
| 2026-08-24 | `b1ee931` | `localtime_r` 사용 시 glibc 확장 유지 |
| 2026-08-25 | `7db4236` | 정책 전체 불일치(`mismatch`) 모드 추가 |

## 상세 작업 내용

### 1. 문맥 조건 검증 및 일정 조건 확장 — `d407159`

- Wi-Fi, Bluetooth, 프로세스, 네트워크, 장치 조건의 CSV 입력을 검증하고, 잘못된 조건 문자열은 정책을 활성화하지 않도록 처리했다.
- 시간 정책을 시 단위뿐 아니라 `HH:MM` 단위로 평가하고, 요일(`weekdays`) 조건 및 자정을 넘는 시간 구간을 처리하도록 확장했다.
- 정책 형식의 하위 호환성을 유지했다. 기존 시 단위 정책과 요일이 없는 정책은 계속 해석할 수 있다.
- API 서버, 자동 실행 컨텍스트 레지스트리, FUSE 정책 평가기가 동일한 조건 의미를 사용하도록 맞췄다.
- React UI에는 조건 문자열을 정규화·표시하기 위한 `policyCondition.js`와 관련 테스트를 추가했다.

### 2. FUSE 빌드 호환성 보완 — `a12f9a2`, `b1ee931`

- `_DEFAULT_SOURCE`가 glibc 확장 기능을 가리지 않도록 Makefile과 FUSE 소스의 정의 위치를 조정했다.
- `localtime_r` 사용 시에도 필요한 glibc 확장이 유지되도록 수정했다.
- 결과적으로 정책 평가 시간 처리에서 사용하는 POSIX/glibc API의 컴파일 호환성을 보완했다.

### 3. 정책 전체 불일치 모드 추가 — `7db4236`

- 정책에 `mode` 필드를 추가하고 기본값은 기존 동작과 같은 `match`로 설정했다.
- `mismatch`는 시간·요일·문맥 조건을 모두 평가한 뒤, 하나라도 만족하지 않을 때 정책을 적용한다.
- 아무 조건도 없는 `mismatch` 정책은 항상 적용되는 정책이 되는 것을 막기 위해 API·파서·자동 실행 경로에서 거부한다.
- 저장 문자열 끝에 `mode:match` 또는 `mode:mismatch`를 기록하고, 기존 정책은 모드 정보가 없어도 `match`로 읽어 하위 호환성을 유지한다.
- 정책 생성/수정 API, 정책 문자열 파싱·직렬화, 자동 실행 평가, FUSE 평가, 프런트엔드 폼이 모드 값을 함께 처리하도록 연결했다.
- UI 보조 모듈 `policyMode.js`와 일정 처리 모듈·테스트를 추가하여 모드 및 일정 상태를 일관되게 표현했다.

## 영향 범위

| 영역 | 변경 내용 |
| --- | --- |
| 정책 표현 | 긍정 문맥·일정 조건과 `mode:match`/`mode:mismatch` 저장 형식 지원 |
| 백엔드 API | 입력 정규화, 유효성 검사, 정책 파싱·직렬화, 현재 문맥 기반 정책 판정 보완 |
| FUSE/C 엔진 | 분 단위·요일·자정 통과 일정과 부정 문맥 조건을 평가하고 기존 API 호환성 유지 |
| 자동 실행 | 저장된 정책을 읽어 모드·부정 조건까지 포함해 현재 문맥과 비교 |
| 프런트엔드 | 조건/모드/일정 보조 모듈 및 정책 폼 처리 추가 |
| 테스트 | Python API·외부 앱 테스트, C FUSE 정책 테스트, 프런트엔드 단위 테스트 확장 |

## 주요 변경 파일

- `src/backend/api_server.py`
- `src/external_app.py`
- `src/policy_eval.c`, `include/policy_eval.h`, `src/fuse_passthrough.c`
- `src/frontend/src/App.jsx`
- `src/frontend/src/policyCondition.js`, `src/frontend/src/policyMode.js`, `src/frontend/src/policySchedule.js`
- `tests/c/test_fuse_policy.c`, `tests/test_api_server.py`, `tests/test_external_app.py`

## 범위 메모

이 문서는 재현 가능한 브랜치 이력인 `origin/feat/integrated..feat/filesystem-enhancements`의 **커밋된 변경**만 정리했다. 현재 작업 트리에 남아 있는 미커밋 수정 사항은 브랜치 확정 작업으로 보지 않아 포함하지 않았다.
