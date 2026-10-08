# CAAFS — Context-Aware FUSE File System

**지금 어디에 있고, 무엇이 켜져 있느냐에 따라 파일 접근이 달라지는 리눅스 파일시스템.**

광운대학교 컴퓨터정보공학부 졸업작품 (`2026_Kwangwoon_Univ_ohyes`).

---

## 무엇을 푸는가

기존 리눅스 권한은 **"누가"** 접근하는지만 본다. 같은 사용자라면 강의실에서든 카페에서든
똑같이 열린다. 그래서 "회사 밖에서는 설계도를 못 열게" 같은 요구는 권한으로 표현할 수 없고,
결국 사람의 주의력에 맡겨진다.

CAAFS 는 여기에 **"언제 · 어디서 · 무엇과 함께"** 라는 축을 더한다.

```
            기존 파일 권한                        CAAFS
    ┌──────────────────────────┐    ┌──────────────────────────────────┐
    │  누가 (uid/gid)          │    │  누가  +  언제 (시각·요일)       │
    │      ↓                   │    │         +  어디 (WiFi/게이트웨이)│
    │  열린다 / 안 열린다      │    │         +  무엇과 (BT·USB·프로세스)│
    └──────────────────────────┘    └──────────────────────────────────┘
```

문맥 조건을 만족하면(또는 **벗어나면**) 파일이 차단되고, 읽기 전용이 되고, 목록에서
**사라지고**, 혹은 자동으로 열린다. 정책은 파일마다 `user.cafs.policy` 확장 속성(xattr)에
붙고, FUSE 데몬이 파일 접근 때마다 실시간 문맥과 대조해 판정한다.

---

## 대표 시나리오

| 상황 | 정책 | 사용자가 보는 것 |
|---|---|---|
| 강의실 WiFi 를 벗어남 | `wifi` 조건 + `mismatch` + `deny`+`hide` | 강의자료가 **목록에서 사라진다** |
| USB 를 꽂음 | `device` 조건 + `read_only` | 폴더가 읽기 전용이 되어 반출이 막힌다 |
| 강의실에 들어옴 | `wifi` 조건 + `auto_run` | 강의자료가 **저절로 열린다** |
| 강의실을 나감 | 위 정책의 `auto_close` | 열려 있던 문서가 저장되고 닫힌다 |
| 평일 업무시간만 허용 | `weekdays=1..5` + `start/end` + `mismatch` | 주말·야간에는 안 열린다 |

**이미 열어 둔 파일도 막힌다.** 문맥 변화는 0.2초마다 감시되고 `read` 시스템 콜마다 다시
판정하므로, 강의실을 나가면 화면에 떠 있던 파일도 최대 0.2초 뒤 접근이 끊긴다.

---

## 동작 원리

```
  ┌───────────── 감지기 5종 (독립 프로세스) ─────────────┐
  │  wifi      bt      gateway     dev(USB)    process   │
  └───┬────────┬──────────┬───────────┬───────────┬──────┘
      │        │          │           │           │   DGRAM_Event
      └────────┴────────┬─┴───────────┴───────────┘   (Unix 소켓)
                        ▼
              ┌──────────────────────┐
              │  context_aggregator  │  단독 writer
              │   + 상태 TUI         │
              └──────────┬───────────┘
                         │  POSIX 공유 메모리 /caafs_context
            ┌────────────┼─────────────┬──────────────┐
            ▼            ▼             ▼              ▼
    ┌──────────────┐ ┌─────────┐ ┌──────────┐  ┌─────────────┐
    │ caafs_daemon │ │ api_    │ │ external │  │ 웹 대시보드 │
    │ (FUSE 집행)  │ │ server  │ │ _app     │  │ (React)     │
    └──────┬───────┘ └────┬────┘ └──────────┘  └─────────────┘
           │              │       auto_run/close
           │              │ xattr 읽기·쓰기
           ▼              ▼
    /tmp/fuse_mount  ──▶  /tmp/fuse_root
    (정책이 평가됨)       (실제 파일 + 정책 xattr)
```

- **감지기**는 각자 신호 하나씩만 본다. 하나가 죽어도 나머지는 돈다.
- **aggregator** 만 공유 메모리에 쓴다(단독 writer). 나머지는 전부 읽기 전용이다.
- **caafs_daemon** 은 `open`/`read`/`write`/`readdir` 등 **18개 FUSE 콜백**에서 정책을 집행한다.
- 정책은 **파일 → 부모 폴더 → 루트** 순으로 상속되며, `show` 액션으로 상속을 끊을 수 있다.

---

## 빠른 시작

Ubuntu 22.04 기준.

```bash
bash SETUP.sh          # 의존성 설치 + fuse.conf 설정 + 최초 빌드 (신규 PC 에서 1회)
bash CHECK.sh          # 데모 직전 환경 점검 (읽기 전용)

./test.sh run          # 전체 스택 실행 (컴포넌트별 터미널)
./test.sh webui        # GUI·하드웨어 없이 웹 UI 만 (문맥은 비어 있음)
./test.sh stop         # 정리
```

실행 후 브라우저에서 `http://localhost:5173` — 실시간 문맥을 보고 정책을 건다.

**주의**

- `caafs_daemon` 은 **sudo 없이** 띄운다. root 로 띄우면 백업 파일이 root 소유가 되어
  API 서버가 `user.*` xattr 을 쓰지 못한다.
- `context_aggregator` 가 공유 메모리를 먼저 만들어야 나머지가 붙을 수 있다 —
  실행 순서가 중요하다(`test.sh` 가 지켜 준다).
- `Run_All.sh` / `Detector_test.sh` 는 **현재 시연 경로가 아니다**. 개발 중 모듈 확인용이며
  인터페이스명이 하드코딩돼 있고 기본 NIC 를 내린다.

---

## 정책 포맷

파일의 `user.cafs.policy` xattr 에 파이프(`|`) 구분 문자열로, 한 줄에 규칙 하나씩 저장된다.

```
rule_id|start|end|wifi|bt|process|network|device|action[|option][|weekdays]|mode:match|mismatch
```

| 필드 | 의미 | 예 |
|---|---|---|
| `start`/`end` | 시각 범위. `H` 또는 `H:M`, 쉼표로 여러 구간. `start > end` 면 자정을 넘는다 | `9,13` · `12:30,18` |
| `wifi` | 주변 WiFi BSSID 목록 | `aa:bb:cc:dd:ee:ff` |
| `bt` | 주변 블루투스 MAC 목록 | `11:22:33:44:55:66` |
| `process` | 실행 중 프로세스 경로 목록 | `/usr/bin/chrome` |
| `network` | 접두어 있는 네트워크 조건 | `gw:<mac>` · `subnet:<cidr>` · `vpn:on` · `connected_wifi:<bssid>` · `connected_bt:<mac>` |
| `device` | 연결 장치 조건 | `device:<subsystem>:<model>:<serial>:<name>` |
| `action` | `deny` · `read_only` · `auto_run` · `show` | — |
| `option` | `deny` 면 `hide`, `auto_run` 이면 `auto_close` (`true`/`false`) | `true` |
| `weekdays` | ISO 요일 CSV (월=1 … 일=7). 제약 없으면 생략 | `1,2,3,4,5` |
| `mode` | `match`(조건이 맞을 때) / `mismatch`(조건에서 **벗어났을 때**) | `mode:mismatch` |

- 조건 필드가 `X` 이거나 비어 있으면 **제약 없음**이고, 조건들은 전부 **AND** 로 묶인다.
- `mismatch` 는 조건이 하나도 없으면 거부된다 — "항상 적용되는 정책"이 되는 것을 막는다.
- 액션 우선순위: `show` > `deny`+`hide` > `deny` > `read_only` > `auto_run`.
- 4/6/7/8/9/10/11 필드의 옛 포맷도 계속 읽힌다(`mode` 없으면 `match`).

**예시**

```
r1|9|18|X|X|X|X|X|deny|true|1,2,3,4,5|mode:match
  → 평일 9~18시에 차단하고 목록에서도 숨긴다

r2|X|X|aa:bb:cc:dd:ee:ff|X|X|X|X|deny|true|mode:mismatch
  → 그 WiFi 가 안 잡히면(강의실 밖) 차단 + 숨김

r3|X|X|X|X|X|X|device:usb:0781:5591:4C530001120708117362:SanDisk Cruzer_Blade|read_only|false|mode:match
  → 등록한 그 USB 를 꽂으면 읽기 전용. 값 전체가 정확히 일치해야 하므로 손으로 적지 말고
    웹 UI 의 장치 드롭다운에서 고른다(`usb` 는 `model` 이 `<idVendor>:<idProduct>` 라
    콜론이 하나 더 들어간다)
```

> 이 포맷은 **세 곳에서 독립적으로 파싱된다** — `src/policy_eval.c`(C, FUSE 집행),
> `src/backend/api_server.py`(직렬화·검증), `src/external_app.py`(auto_run 집행).
> 포맷을 바꾸면 셋을 함께 고쳐야 한다.

---

## 저장소 구조

```
├── src/
│   ├── context_aggregator.c   문맥 수집·공유 메모리 단독 writer + TUI
│   ├── fuse_passthrough.c     FUSE 데몬 — 정책 집행 (18개 콜백)
│   ├── policy_eval.c          정책 문자열 평가기 (C)
│   ├── external_app.py        auto_run / auto_close + 차단 팝업
│   ├── backend/api_server.py  Flask API — 문맥 조회·정책 CRUD
│   └── frontend/              React + Vite + Tailwind 대시보드
├── detector/                  감지기 5종 (wifi·bt·gateway·dev·process)
├── include/                   C↔Python 공유 계약 (Context 구조체·소켓 경로)
├── tests/                     자동 테스트 (마운트·하드웨어 불필요)
├── QA/                        e2e·수동 QA·문맥 주입기 (마운트·GUI·하드웨어 필요)
├── mem/                       메모리 사용량 측정
├── scenarios/                 시연 시나리오 픽스처
└── 트러블슈팅/                결함별 원인·근거·수정 기록
```

---

## 검증

```bash
make test        # C + Python 자동 테스트
make qa          # 빌드 + 단위 + e2e 시나리오  → QA/.last_report.md
make qa-manual   # 하드웨어·GUI 수동 QA 진행 도우미 (대화형)
make qa-autorun  # auto_run/auto_close 15조건 (X11 필요)
```

`tests/` 와 `QA/` 는 **"무엇이 필요한가"** 로 나뉜다 — `tests/` 는 빌드·파일시스템만 있으면
되는 것, `QA/` 는 마운트·GUI·하드웨어가 필요한 것.

**`QA/tools/fake_context.py`** 가 공유 메모리에 가짜 문맥을 주입하므로, **WiFi 동글이나 USB
없이도 문맥 조건을 검증할 수 있다.** 소비자가 공유 메모리만 읽는 구조라서 가능하다.

전수 목록은 `QA/테스트_매트릭스.md`(123개 항목), 검증되지 않는 부분은 `QA/사각지대.md`,
고칠 것의 우선순위는 `기타/미해결_현황_2026-09-30.md` 에 있다.

---

## 위협 모델과 한계

**무엇을 막는가** — 정상 사용자가 **잘못된 문맥에서 파일을 여는 것**. 부주의·습관에 의한
유출을 구조적으로 막는 것이 목표다.

**무엇을 막지 않는가** (설계상 범위 밖)

| 한계 | 이유 |
|---|---|
| 백업 디렉터리(`/tmp/fuse_root`) 직접 접근 | FUSE passthrough 구조상 원본 경로가 남는다. 완전 차단은 커널 LSM 수준이 필요 |
| 같은 계정의 다른 프로세스가 하는 문맥 위조 | 공유 메모리 객체·세마포어·수집기 소켓은 **수집기를 띄운 계정과 root 만** 쓸 수 있다(`0600`·`srwx------`). 다른 계정이 이름을 먼저 차지하면 수집기·데몬이 시작을 거부한다. 같은 계정 안에서는 막지 않는다 (`fake_context.py` 가 그 예) |
| root 권한을 가진 능동적 공격자 | 데몬·공유 메모리·xattr 을 모두 우회할 수 있다 |
| **이미 읽어간 데이터** | 앱 메모리에 올라갔거나 커널 페이지 캐시에 남은 내용은 회수할 수 없다. 열어 둔 작은 파일은 문맥을 벗어나도 그 내용이 계속 읽힌다 — 새로 열거나 캐시가 회수된 뒤에는 막힌다 |

**막고 있는 것** — 마운트를 통한 정책 삭제는 차단된다. `user.cafs.policy` 에 대한
`setxattr`/`removexattr` 은 문맥과 무관하게 `-EACCES` 다. 정책 변경은 API 서버가 백업 경로로
직접 수행한다. **감지기를 죽여 문맥을 얼리는 우회도 막힌다** — 정책이 참조하는 문맥의
갱신이 임계(축별 5~90초)를 넘으면 판정 불가로 보고 차단한다.

**알려진 제약**

- API 서버에 인증이 없고 현재 `0.0.0.0` 에 바인드된다 — 로컬 데모 전제.
- `policy-manager/Policy_CLI/cli_configurator.py` 는 **legacy** 다. 구조체와 정책 포맷이
  현행과 어긋나 있으므로 시연 경로에서 제외한다.
- 감지기가 멎어 문맥이 오래되면 **그 문맥을 쓰는 정책은 차단으로 판정된다**(fail-close).
  급히 푸는 수단은 없다 — 감지기를 다시 띄우는 것이 유일한 복구다.

---

## 문서

| 문서 | 내용 |
|---|---|
| `CLAUDE.md` | 아키텍처·IPC·빌드의 상세 설명 (가장 두꺼움) |
| `PolicyPriorityDesign.md` | 정책 우선순위·상속 설계 근거 |
| `Doc/claude/인터페이스_명세서.md` | 컴포넌트 간 인터페이스 |
| `QA/테스트_매트릭스.md` | 모듈·기능 123개 항목 전수 검증 현황 |
| `mem/최종_메모리사용량.md` | 메모리 사용량 측정 결과 |
| `트러블슈팅/` | 결함별 원인 분석과 수정 기록 |

---

## 요구 환경

Ubuntu 22.04 / libfuse 3 / Node 22 / Python 3.10+.
xattr 을 지원하는 파일시스템(ext4 등)이 필요하다.
`wifi_detector` 만 `wpa_cli` 때문에 sudo 가 필요하다.
