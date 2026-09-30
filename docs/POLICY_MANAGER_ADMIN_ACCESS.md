# 정책 설정기 운영체제 관리자 승인

## 보안 모델

CAAFS, FUSE 데몬, Flask API, React/Vite 서버는 일반 사용자 권한으로 실행한다. root 권한은
`caafs-policy-manager`가 Ed25519 개인키로 짧은 수명의 capability를 서명할 때만 사용한다.
Flask는 root 전용 개인키를 읽지 않고 `/etc/caafs/policy-manager-public.pem` 공개키로만 서명을
검증한다.

정책 설정기 URL을 직접 열면 잠금 화면만 표시된다. root가 발급한 URL의 fragment는 HTTP 요청이나
서버 로그로 전달되지 않으며, 브라우저가 토큰 교환을 시작하면 주소 표시줄에서 즉시 제거된다.
토큰은 발급 후 5분 동안만 유효하고 다음 값에 묶인다.

- 충분히 긴 무작위 `jti`
- `iat`, `exp`, `aud=caafs-policy-manager`, `action=open`
- 일반 사용자로 실행 중인 Flask 프로세스의 UID
- 현재 Flask 프로세스의 공개 instance nonce

Flask는 서명·audience·action·시간·최대 수명·UID·instance nonce를 검증하고 `jti`를 원자적으로
소비한 후 30분짜리 서버 측 세션으로 교환한다. 같은 프로세스에서 같은 `jti`는 다시 쓸 수 없다.
Flask 재시작 시 instance nonce도 바뀌므로 재시작 전 발급된 미교환 URL 역시 무효가 된다.

관리자 세션 쿠키는 `HttpOnly`, `SameSite=Strict`, `Path=/api` 속성을 사용한다. HTTPS 배포에서는
`CAAFS_ADMIN_COOKIE_SECURE=true`로 `Secure`도 적용한다. 정책 변경과 로그아웃은 세션별 CSRF 토큰 및
허용된 로컬 `Origin`을 함께 검증한다. `revoke`는 브라우저 CSRF 대신 `action=revoke`인 60초짜리
root 서명 capability를 검증한다.

## 설치 및 실행

Python 의존성과 실행 비트는 일반 초기 설정 과정에서 설치된다.

```bash
bash SETUP.sh
```

이미 환경을 설정한 저장소라면 다음 두 명령을 한 번 실행한다.

```bash
python3 -m pip install -r requirements.txt
chmod 0755 policy-manager/caafs-policy-manager
```

최초 한 번 Ed25519 키를 설치한다.

```bash
sudo ./policy-manager/caafs-policy-manager setup
```

`/etc/caafs`는 `root:root`, `0755`, 개인키는 `root:root`, `0600`, 공개키는 `root:root`, `0644`로
설치된다. 기존 키가 하나라도 있으면 `setup`은 덮어쓰지 않고 실패한다. 키 교체가 필요하면 먼저
`revoke`한 뒤 운영자가 기존 키를 별도로 백업·제거해야 한다. 키 교체는 미교환 URL을 무효화하지만,
이미 만들어진 메모리 세션은 revoke 또는 Flask 재시작 전까지 남으므로 순서를 지켜야 한다.

전체 스택은 계속 일반 사용자로 실행한다.

```bash
./Run_All.sh
```

정책 설정기 접근 URL을 발급한다.

```bash
sudo ./policy-manager/caafs-policy-manager open
```

출력된 `http://127.0.0.1:5173/#admin-token=...` URL을 5분 안에 한 번만 연다. root 셸에서 직접
실행해 `SUDO_UID`가 없다면 Flask 실행 사용자의 UID를 명시한다.

```bash
sudo ./policy-manager/caafs-policy-manager open --target-uid "$(id -u caafs사용자)"
```

현재 키와 API 상태를 확인하거나 모든 관리자 세션을 폐기한다.

```bash
./policy-manager/caafs-policy-manager status
sudo ./policy-manager/caafs-policy-manager revoke
```

`status`는 키 내용, 토큰, 세션 ID를 출력하지 않는다.

### 운영 배포 시 CLI 신뢰 경계

저장소 안의 상대경로 명령은 개발·시연용이며, **root가 실행하기 전에 checkout과 CLI 파일을 신뢰할 수
있어야 한다.** 일반 사용자가 수정할 수 있는 스크립트를 그대로 `sudo`로 실행하면 그 사용자가
스크립트를 바꿔 root 코드를 실행할 수 있으므로 관리자 승인 모델이 성립하지 않는다.

운영 환경에서는 관리자가 검토한 CLI를 root 소유 경로에 설치하고 그 복사본만 실행한다.

```bash
sudo install -o root -g root -m 0755 \
  ./policy-manager/caafs-policy-manager /usr/local/sbin/caafs-policy-manager
sudo /usr/local/sbin/caafs-policy-manager setup
sudo /usr/local/sbin/caafs-policy-manager open
sudo /usr/local/sbin/caafs-policy-manager revoke
```

업데이트할 때도 새 파일을 먼저 검토한 뒤 `install`로 교체한다. 저장소의 일반 사용자 소유 파일을
root 소유 설치본에 자동 동기화하지 않는다.

## 네트워크와 설정

기본 바인딩은 Flask `127.0.0.1:5000`, Vite `127.0.0.1:5173`이다. CORS와 Origin 검사는
`http://127.0.0.1:5173`, `http://localhost:5173`만 허용한다. 이 기능은 원격 관리 기능이 아니다.

테스트와 명시적인 운영 설정에 사용할 수 있는 환경 변수는 다음과 같다.

- `CAAFS_POLICY_MANAGER_PUBLIC_KEY`: Flask가 읽을 공개키 경로
- `CAAFS_POLICY_MANAGER_CONFIG_DIR`: 관리 CLI의 키 디렉터리(기본 `/etc/caafs`)
- `CAAFS_POLICY_MANAGER_API`: 관리 CLI가 호출할 loopback API
- `CAAFS_POLICY_MANAGER_URL`: `open`이 출력할 프론트엔드 URL
- `CAAFS_FLASK_UID`: `SUDO_UID`가 없을 때 명시할 Flask UID
- `CAAFS_API_HOST`, `CAAFS_FRONTEND_HOST`: 외부 바인딩을 명시적으로 선택할 때 사용
- `CAAFS_ADMIN_ALLOWED_ORIGINS`: 외부 프론트엔드를 허용할 때 함께 제한적으로 설정
- `CAAFS_ADMIN_COOKIE_SECURE`: HTTPS에서 `true`로 설정

외부 인터페이스를 허용하려면 TLS, 방화벽, 신뢰할 수 있는 origin을 함께 설계해야 한다. 기본 로컬
보안 모델에서는 외부 바인딩을 사용하지 않는다.

## 보호 범위와 제한사항

- 인증이 필요한 API는 `GET /api/files`, `GET /api/policies`, `POST /api/policy`,
  `DELETE /api/policy`다. `GET /api/context`는 `external_app.py`가 사용하므로 loopback에서 인증 없이
  유지한다.
- 세션과 사용 완료 JTI는 메모리에만 저장된다. Flask 재시작은 모든 세션을 폐기하고 instance nonce를
  교체해 이전 미교환 토큰도 무효화한다.
- 공개키가 없거나 읽을 수 없으면 토큰 교환은 fail-close하며 정책 API도 인증 세션 없이는 열리지 않는다.
- 기존 `Policy_CLI/cli_configurator.py`는 Linux에서 EUID 0이 아니면 시작을 거부한다. root의
  `setxattr` 호출은 대상 파일의 소유권을 변경하지 않는다. FUSE 마운트 경로를 입력하면
  `CAAFS_FILE_ROOT`의 상대경로를 `CAAFS_POLICY_BACKING_ROOT`로 변환해 FUSE의 정책 xattr 차단과
  충돌하지 않게 쓴다. 이 CLI는 오래된 정책 포맷·문맥 구조를 사용하는 legacy 도구라는 기존 제한이
  남아 있다.
- 이 인증은 웹/UI와 Flask 정책 API 접근을 보호한다. **백업 저장소 파일의 소유자는
  `user.cafs.policy` xattr을 백업 경로에서 직접 변경할 수 있다.** 저장소 소유권 분리, privileged
  broker 또는 다른 xattr namespace를 통한 보호는 별도의 보안 과제다.
- Flask/API 소스, 실행 스크립트와 프로세스를 동일한 일반 사용자가 임의로 교체·종료할 수 있는
  환경에서는 이 기능이 그 사용자에 대한 강한 OS 보안 경계가 되지 않는다. 운영 배포에서는 프로그램
  파일과 service unit은 root 소유·일반 사용자 쓰기 불가로 설치하고, 서비스 프로세스만 제한된 전용
  사용자로 실행해야 한다. 이 조치는 API를 root로 실행하라는 뜻이 아니다.
- 현재 서버 측 세션은 프로세스 메모리에만 있다. 단일 Flask 프로세스에는 적합하지만 다중 worker로
  확장하면 worker마다 세션과 사용 완료 JTI가 달라질 수 있으므로 공유 저장소 또는 단일 인증 worker가
  필요하다.
- Flask와 Vite의 내장 개발 서버는 loopback 개발·시연용이다. 외부 노출이 필요하면 TLS와 방화벽뿐
  아니라 신뢰할 수 있는 WSGI/정적 파일 서버, 정확한 Origin과 `Secure` 쿠키 설정을 함께 적용한다.
- 로컬 root는 신뢰 경계 안에 있다. root는 개인키와 프로세스 메모리, 파일시스템에 접근할 수 있으므로
  이 모델은 악의적인 root를 방어하지 않는다.

## 검증

저장소 자동 검증은 임시 디렉터리와 테스트 키만 사용하며 `/etc`를 변경하지 않는다.

```bash
python3 -m unittest discover -s tests -p 'test_*.py' -v
cd src/frontend && npm run build
```

실제 Ubuntu에서는 setup/open/일회용 교환/로그아웃/revoke와 loopback 바인딩을 추가로 수동 확인한다.
