# 테스트 안내

> **각 파일 머리 주석의 `QA-LEVEL:` / `QA-WHAT:` 을 보면** 그게 무엇이고 언제 돌리는지 나온다.
> `tests/` 는 대체로 L0~L1(빌드·파일시스템만), `QA/` 는 L2~L4(마운트·GUI·하드웨어)다.

> **`QA/` 와의 관계**: 나누는 기준은 "단위 vs 통합" 이 아니라 **무엇이 필요한가** 입니다.
> `tests/` 는 **빌드나 파일시스템만 있으면 되는 것**(L0~L1), `QA/` 는 **마운트·GUI·하드웨어가
> 필요한 것**(L2~L4)입니다. 그게 실제로 궁금한 것 — "지금 이걸 돌릴 수 있나" — 이기 때문입니다.
>
> 그래서 `test_fuse_integration.c` 처럼 **실제 xattr 을 쓰는 것도 `tests/` 에 있습니다.**
> 마운트가 필요 없으니까요. `QA/run_qa.sh` 가 내부에서 `make test` 를 부르므로
> **여기 있는 것을 `QA/` 에서 다시 구현하지 마세요.**

테스트는 실행 비용과 필요한 환경에 따라 세 단계로 나뉩니다.

## 1. 자동 테스트

```bash
python3 -m pip install -r requirements.txt
make test
```

`make test`는 다음을 실행합니다.

- `tests/test_api_server.py`: 정책 직렬화, 파일 탐색, 정책 CRUD, 현재 적용
  정책 미리보기, 컨텍스트 API
- `tests/test_external_app.py`: auto_run 등록/갱신, 컨텍스트 매칭,
  auto_close, 컨텍스트 API 오류 처리
- `tests/c/test_fuse_policy.c`: FUSE가 실제로 사용하는 정책 문자열과
  컨텍스트 판정 로직
- `tests/c/test_fuse_integration.c`: 실제 xattr 기반 폴더 상속과 FUSE 변경
  콜백의 접근 차단 로직
- `tests/c/test_policy_edge.c`: 정책 파서·판정의 경계값과 실패 모드
  (빈 필드 밀림·미지원 필드 수·4096B 초과·시간 조회 실패). 알려진 결함은
  KNOWN-FAIL 로 집계하고 고쳐지면 알려준다 — **FAIL 0 이면 통과**
- `tests/c/test_detectors.c`: 하드웨어 없이 검증 가능한 detector 순수 로직

빌드와 자동 테스트, 프론트엔드 빌드를 한 번에 확인하려면 다음을 사용합니다.

```bash
./test.sh check
```

## 2. 헤드리스 Web UI 통합 확인

```bash
./test.sh webui
# 브라우저에서 http://127.0.0.1:5173 확인
./test.sh stop
```

이 모드는 aggregator, FUSE, API, frontend만 실행합니다. 실제 하드웨어가
필요한 detector와 `external_app.py`는 실행하지 않으므로 컨텍스트가 비어
있는 것이 정상입니다.

## 3. 실제 장치 통합 확인

Ubuntu/VM에서 다음을 실행합니다.

```bash
./test.sh run
```

Wi-Fi, Bluetooth, process, gateway, device detector까지 별도 터미널에서
실행됩니다. 정책 생성·FUSE 차단·auto_run 확인은 `QA/수동_체크리스트.md`(정본)와
`QA/autorun/run.sh` 를 따릅니다.

FUSE 마운트와 Wi-Fi/Bluetooth/USB 검사는 커널, 권한, 실제 장치 상태에
의존하므로 자동 단위 테스트와 분리되어 있습니다.

다만 **Wi-Fi/Bluetooth/USB 문맥은 이제 하드웨어 없이도 검증할 수 있습니다.**
`QA/tools/fake_context.py` 가 공유 메모리에 문맥을 직접 써넣으므로, 마운트된
파일시스템에서 조건부 정책이 동작하는지는 `make qa` 로 자동 확인됩니다.
실제 장치가 반드시 필요한 것은 감지기 자체(`wpa_cli`/D-Bus/udev 경로)와
GUI 동작뿐이며, 그 목록은 `QA/수동_체크리스트.md` 에 있습니다.

자동 통합 테스트는 현재 의미도 함께 고정합니다. `show`와 `auto_run`은
FUSE 차단 상태가 아니므로, 자식의 해당 정책만으로 부모의 `deny` 또는
`read_only` 상속을 취소하지 않습니다.
