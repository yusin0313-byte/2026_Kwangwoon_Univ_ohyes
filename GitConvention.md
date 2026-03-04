# Context-aware Fuse File system : Git Convention 가이드

본 문서는 프로젝트의 명확한 커밋 히스토리 관리와 원활한 협업을 위해 지켜야 할 Git 브랜치 전략, 브랜치 명명 규칙, 그리고 커밋 메시지 작성 규칙을 정의합니다.

## 1. 브랜치 전략 (Branch Strategy)
3인 규모의 팀에서 빠른 배포와 간단한 협업을 진행하기 위해 **GitHub Flow**를 기본 전략으로 채택합니다.

* **`master` (또는 `main`)**: 항상 프로덕션 배포가 가능한 안정적인 상태를 유지하는 단일 브랜치입니다.
* **`Feature` 브랜치**: 새로운 기능 개발이나 버그 수정을 위한 작업 브랜치입니다. `master`에서 파생되며, 작업이 완료되면 Pull Request(PR)를 통해 코드 리뷰를 거친 후 `master`에 병합(Merge)합니다.

## 2. 브랜치 명명 규칙 (Branch Naming Convention)
브랜치 이름만으로도 어떤 작업을 수행하는지 파악할 수 있도록 작성합니다.

* **형식**: `<prefix>/<issue-number>-<short-description>` 또는 `<prefix>/<short-description>`
* **규칙**:
  * 알파벳 소문자(a-z), 숫자(0-9), 하이픈(-)만 사용합니다.
  * 단어 사이의 공백이나 언더스코어(_) 대신 하이픈(-)을 사용하여 가독성을 높입니다.
* **Prefix (접두어) 종류**:
  * `feature/` : 새로운 기능 개발
  * `bugfix/` : 버그 수정
  * `hotfix/` : 프로덕션 환경의 치명적인 버그 긴급 수정
  * `release/` : 새로운 버전 릴리즈 준비
  * `docs/` : 문서 작성 및 수정
* **예시**: `feature/login`, `bugfix/navbar-overflow`, `feature/PROJ-123-footer-links`

## 3. 커밋 메시지 규칙 (Commit Message Convention)
명확한 커밋 히스토리를 위해 **Conventional Commits 1.0.0** 스펙을 따릅니다.

### 3.1. 커밋 메시지 구조
```text
<타입>([선택사항인 적용 범위]): <설명(제목)>
<빈 줄>
[선택사항인 본문]
<빈 줄>
[선택사항인 꼬리말]
```
### 3.2. 커밋 타입 (Type)
feat: 새로운 기능 추가
fix: 버그 수정
docs: 문서 변경
style: 코드 포맷팅, 세미콜론 누락 수정 등 코드의 기능에 영향을 주지 않는 변경 사항
refactor: 동작은 그대로 유지하되 코드를 재구성하는 리팩토링 작업
test: 누락된 테스트 추가 또는 기존 테스트 코드 수정
chore: 빌드 프로세스 변경, 패키지 매니저 설정 등 기타 작업
perf: 성능을 향상시키는 코드 변경
### 3.3. 작성 가이드 (핵심 규칙)
제목과 본문은 빈 줄로 분리합니다.
제목은 50자 이내로 제한합니다.
제목 끝에 마침표(.)를 찍지 않습니다.
제목은 명령문(Imperative mood)으로 작성합니다. (예: "Fix bug")
본문은 72자마다 줄바꿈을 합니다.
본문은 '어떻게' 변경했는지보다, '무엇을' 그리고 '왜' 변경했는지 구체적으로 설명합니다.
### 3.4. 단절적 변경 (BREAKING CHANGE)
API나 주요 로직에 하위 호환성을 깨는 중대한 변경이 발생한 경우, 커밋 꼬리말에 BREAKING CHANGE:라고 적거나, 커밋 타입 바로 뒤에 !를 붙여 주의를 줍니다.
예: feat(api)!: send an email to the customer...
## 4. (선택) 커밋 컨벤션 강제화 도구 설정
팀원 모두가 컨벤션을 동일하게 지킬 수 있도록 Husky와 Commitlint를 도입하는 것을 권장합니다. 잘못된 양식의 커밋을 방지할 수 있습니다.
### 설치 및 세팅 (Yarn 기준):
```text
yarn add -D husky @commitlint/config-conventional @commitlint/cli
yarn run postinstall
npx husky add .husky/commit-msg "yarn commitlint --edit \$1"
```
### .commitlintrc.json 파일 생성:
{
  "extends": ["@commitlint/config-conventional"]
}
