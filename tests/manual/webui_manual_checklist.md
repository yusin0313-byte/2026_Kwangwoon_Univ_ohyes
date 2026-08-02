# 웹 UI / 담당 영역 수동 테스트 체크리스트

isum450 담당 범위(`src/backend/api_server.py`, `src/frontend/src/App.jsx`,
`src/external_app.py`)와 FUSE 폴더 상속/우선순위(`fuse_passthrough.c`)를
VM에서 직접 확인하는 순서입니다.

## 0. 환경 준비

```bash
git pull
./test.sh webui
```

- `.webui_test/logs/`에 서비스별 로그가 남습니다. 뭔가 안 뜨면 여기부터 확인.
- `webui` 모드는 **detector와 external_app.py를 안 띄웁니다** (헤드리스 VM 친화적으로
  일부러 뺐음). 팝업/auto_run까지 보려면 아래처럼 별도 터미널(실제 DISPLAY 있는
  세션)에서 직접 띄우세요:
  ```bash
  CAAFS_DATA_ROOT=/tmp/fuse_root \
  CAAFS_CONTEXT_API=http://127.0.0.1:5000/api/context \
  python3 src/external_app.py
  ```

## 1. 자동 테스트로 기반부터 확인

```bash
make test
```
Python 테스트와 C 테스트 실행 파일 3개가 모두 통과하는지 먼저 확인합니다.
여기서 실패하면 아래 수동 확인보다 자동 테스트 실패를 먼저 해결합니다.

## 2. 웹 UI 뜨는지 확인

- [ ] `http://127.0.0.1:5173` 접속, 대시보드 로딩됨
- [ ] 문맥 카드들(Wi-Fi/BT/Device/Process)이 빈 상태로 정상 표시됨 (detector 안 띄웠으니 비어있는 게 정상)
- [ ] "정책 스캔 및 관리"에서 폴더 선택 → 스캔 → 빈 목록이라도 에러 없이 표시됨

## 3. 파일/폴더 정책 생성

- [ ] 정책 폼에서 "파일"/"폴더" 토글 전환 시 서버 파일 브라우저가 각각 파일 선택 모드/폴더 선택 모드로 바뀜
- [ ] 실제 파일 하나 골라서 정책 생성 (rule_id, action=deny) → 저장 성공
- [ ] 실제 폴더 하나 골라서 정책 생성 (action=deny, hide 체크) → 저장 성공
- [ ] 스캔 다시 눌러서 방금 만든 두 정책이 목록에 뜨고, 파일/폴더 아이콘이 맞게 구분됨

## 4. 우선순위 미리보기 배지 확인 (이번 세션 핵심 기능)

- [ ] 같은 스캔 폴더 자체에 `deny`, 그 안의 파일 하나에 `show`를 걸고 스캔 → 파일 쪽은 "✅ 지금 적용 중" 배지, 상단에 폴더 자체 정책 배너가 뜸
- [ ] 같은 파일에 `deny`와 `show`를 조건 겹치게 두 줄 걸어보고 → 명시적 허용 예외인 `show` 쪽만 "✅", `deny` 쪽은 "⛔ 덮어써짐 → (show rule_id)"
- [ ] 이미 쓰인 rule_id로 다른 파일에 정책 생성 시도 → 409(중복) 에러 메시지 뜸

## 5. 정책 수정/삭제

- [ ] 정책 테이블에서 "수정" 클릭 → 폼에 기존 값 채워짐 → 값 바꿔서 저장 → 반영됨
- [ ] "삭제" 클릭 → 목록에서 사라짐. 확인하려면 서버에서 직접:
  ```bash
  getfattr -n user.cafs.policy <파일경로>
  ```
  삭제한 rule_id가 실제로 xattr에서 빠졌는지 확인

## 6. 파일 및 폴더 단위 deny/read_only 실동작

- [ ] 마운트 경로(`/tmp/fuse_mount/...`)에서 `deny` 건 파일 `cat` → Permission denied
- [ ] (외부 팝업 창까지 보려면 위 0번의 별도 터미널로 external_app.py 띄운 상태여야 함) 팝업이 뜨는지 확인
- [ ] `read_only` 건 파일: 읽기는 되고 쓰기는 막히는지 확인
- [ ] 폴더에 `deny` 설정 → 하위 파일 `cat`과 새 파일/폴더 생성이 Permission denied
- [ ] 폴더에 `read_only` 설정 → 하위 파일 읽기는 성공하고 쓰기·삭제·이름 변경은 실패
- [ ] 폴더에 `deny + hide` 설정 → 폴더 자체는 부모 목록에 보이지만 폴더 내부 항목은 목록에서 숨겨짐
- [ ] 부모 폴더에 `deny`, 하위 파일에 `read_only` 설정 → 가장 가까운 하위 파일 정책에 따라 읽기는 성공하고 쓰기는 실패
- [ ] 부모 폴더에 `deny`, 하위 파일에 `show` 설정 → 하위 파일의 명시적 `show`가 부모 `deny`를 무효화하여 열기 성공

## 7. auto_run

- [ ] `tests/manual/check_auto_run_scope.sh` 실행 (별도 문서 참고)

## 8. 현재 의미 확인

- `show`는 현재 파일/폴더에 대한 명시적인 허용 override입니다.
  따라서 더 가까운 노드의 `show`는 부모 폴더에서 상속된 `deny`/`read_only`를 취소합니다.
- `auto_run`도 FUSE 접근 자체는 허용하는 명시적 상태이므로, 더 가까운 노드에서 일치하면 부모 접근 제한 탐색을 중단합니다.
  실제 파일 자동 실행과 자동 종료는 `external_app.py`가 별도로 담당합니다.
