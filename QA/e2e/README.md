# E2E 시나리오

실제로 FUSE를 마운트하고 문맥을 바꿔가며 **정책이 의도대로 동작하는지** 확인한다.
시나리오 하나 = 파일 하나.

## 준비

```bash
make                                            # caafs_daemon 빌드
python3 -m pip install -r requirements.txt      # posix_ipc
pkill context_aggregator                        # 떠 있으면 문맥이 덮어써진다
```

## 실행

```bash
bash QA/e2e/02_wifi_deny_hide.sh                # 하나만
bash QA/e2e/02_wifi_deny_hide.sh --only 3       # 그 안의 케이스 3만
bash QA/run_qa.sh e2e                           # 전부 (집계·리포트까지 해 준다)
for f in QA/e2e/*.sh; do bash "$f"; done        # 전부, 집계 없이 날것으로
```

`sudo`는 필요 없다. 데몬을 사용자 권한으로 띄우므로 `allow_other`도 필요 없다.
굳이 root로 돌리려면 `QA_USE_SUDO=1`.

## 시나리오 목록

| 파일 | 무엇을 확인하나 | 검증 항목 |
|---|---|---|
| `01_time_deny.sh` | 시간 범위(단일·밤넘김·복수 구간·**분 단위**) 안팎에서 deny가 켜지고 꺼지는가 | D3, E2, E7, M1 |
| `02_wifi_deny_hide.sh` | WiFi 조건 일치 시 목록에서 빠지고 열리지 않는가. 정책은 남아 있는가 | D4, D7, E7, E11, M2 |
| `03_device_read_only.sh` | USB 문맥에서 읽기는 되고 쓰기·삭제만 막히는가 | D4, E7, E8, E9, M3 |
| `04_folder_inherit.sh` | 노드 간=거리, 노드 내=위험도 두 규칙이 각각 맞게 도는가 | E1, E2, E5, E9 |
| `05_folder_hide_rule.sh` | 폴더 자신의 hide가 자기를 안 숨기고 자식만 숨기는가 | E3, E11 |
| `06_context_switch.sh` | **같은 파일이 문맥에 따라 다르게 판정되는가** | A1, E1, E4, K1, M4, M5 |
| `07_move_copy_policy.sh` | mv/cp 시 정책이 따라가는가. 마운트로 정책을 지울 수 있는가(F-1) | E10, E14, E16, M6 |
| `08_stale_read.sh` | **값은 그대로 두고 갱신시각만 밀었을 때**, 또는 **정책만 바꿨을 때**(케이스 6) 이미 열어 둔 fd 가 막히는가 | E26, D16, D17, E28 |
| `09_sema_timeout.sh` | 세마포어를 **쥐고 버티거나 쥔 채 죽어도** 데몬·API 가 멈추지 않는가. 수집기 재시작·`test.sh stop` 이 세마포어를 되살리는가(케이스 5·6 은 `script`·스택 정지 필요, 없으면 건너뜀) | E30 |
| `10_room.sh` | 방 조건 `room:` — AP 별 세기를 주입해 안(차단)·사이(직전 유지)·밖(허용)과 WiFi 낡음 차단, 마운트에서 지문이 안 보이는지 | D20, E32 |
| `11_deny_close_probe.sh` | deny 닫기의 탐침이 데몬 판정을 맞게 읽는가 — 정책 없음·`read_only` 는 allow, `deny`·`deny+hide`·폴더 상속·문맥 낡음은 deny, 삭제는 gone (창 닫기는 손 확인) | H24, H25 |

> **2026-08-26 실측 — `07` 의 복사 거동이 확정됐다.** 케이스 6 은 `★ FIXED` 로 떠서
> `qa_known_fail` 래퍼를 벗겼다(F-1 해결). 케이스 3("그냥 cp 하면 정책이 사라진다")은
> 그대로 통과했다 — `copy_file_range` 승계는 관측되지 않았다. 케이스 4 는 기대를 뒤집었다:
> **`cp --preserve=xattr` 로도 정책은 안 따라간다**(`caf_setxattr` 이 정책 xattr 쓰기를 막는다).
> **마운트 안에서 정책을 복제할 방법은 없다 — 백업 경로에서 하거나 웹 UI 로 다시 건다.**

`06`이 CAAFS의 핵심 주장을 검증한다 — 파일 하나에 조건이 다른 정책 세 줄을 걸고
문맥만 바꿔가며 결과가 바뀌는지 본다.

## 결과 읽는 법

```
 [케이스] 2. 대상 BSSID 감지 → 조건 일치 → 숨김 + 차단
  ✓ 목록에서 숨겨짐: secret/report.pdf
  ✓ 차단됨: secret/report.pdf
  ✓ 정책이 남아 있음: secret/report.pdf

------------------------------------------------------------
 02_wifi_deny_hide  PASS 11 / FAIL 0 / KNOWN-FAIL 0 / FIXED 0
------------------------------------------------------------
```

| 기호 | 의미 | 종료 코드 영향 |
|---|---|---|
| `✓` | 통과 | — |
| `✗` | **실패** — 회귀가 났다 | 있음 (1) |
| `~ KNOWN-FAIL` | 이미 아는 결함. 예상된 실패 | 없음 |
| `★ FIXED` | 아는 결함이 고쳐졌다 | 없음 |

**`FAIL 0`이면 통과다.** KNOWN-FAIL은 종료 코드에 영향을 주지 않는다.

실패하면 아래가 함께 출력되고 `QA/.artifacts/<이름>/failures.txt`에도 남는다.

```
[FAIL] 04_folder_inherit  케이스: 2. 자식의 read_only 가 부모의 deny 를 이긴다
   검증      : 읽을 수 있어야 함: parent/ro.txt
   기대      : cat 종료 코드 0
   실제      : 종료 코드 1 / cat: ...: Permission denied
   재현      : bash QA/e2e/04_folder_inherit.sh --only 2
   관련 소스 : src/fuse_passthrough.c:1063  caf_open 정책 검사
   fuse 로그 : QA/.artifacts/04_folder_inherit/fuse_log.txt
```

## `★ FIXED` 가 떴다면

누군가 알려진 결함을 고쳤다는 뜻이다. 두 가지를 한다.

1. 해당 e2e 스크립트에서 `qa_known_fail "F-x"` 래퍼를 벗긴다
2. `QA/테스트_매트릭스.md`와 `Doc/claude/FUSE_정책_로직_검증.md`의 해당 항목을 해결로 표시

## 격리 방식

```
마운트 지점   mktemp -d /tmp/caafs_qa_mount_XXXXXX   매 실행 새로, 끝나면 제거
백업 경로     /tmp/fuse_root                         소스의 rootdir 과 같아야 한다
작업 범위     /tmp/fuse_root/.qa_<PID>/              ← 여기서만 만들고 지운다
```

백업 경로는 `CAAFS_ROOT_DIR` 로 바꿀 수 있다(`qa_lib.sh:29`). 다만 **소스에 하드코딩된
`fuse_passthrough.c` 의 `rootdir` 과 같은 값이어야** 데몬이 같은 곳을 본다.

- `/tmp/fuse_root` 아래의 **다른 파일은 읽지도 쓰지도 않는다.**
- `trap ... EXIT INT TERM`으로 정상·비정상 종료 모두 언마운트하고 작업 폴더를 지운다.
- PID로 구분하므로 여러 시나리오를 동시에 돌려도 충돌하지 않는다.

## 아는 제약 3가지

**1. `--only`는 케이스가 독립적일 때만 쓸 수 있다.**

`07_move_copy_policy.sh`는 케이스가 앞뒤로 이어진다(케이스 2가 만든 파일을 3이 쓴다).
`--only 3`만 돌리면 파일이 없어 실패한다. 재현할 때는 전체를 돌린다.

**2. 시간은 주입할 수 없다.**

`get_current_hour()`가 시스템 시각을 읽으므로 `fake_context.py`로 못 바꾼다.
`01`은 반대로 **현재 시각을 읽어 그에 맞는 정책을 생성**하는 방식으로 우회한다.
그래서 0시 정각 근처에서는 케이스 3이 건너뛰어질 수 있다.

**3. `auto_run`/`auto_close`는 다루지 않는다.**

`external_app.py`가 집행하고 실제 GUI 앱과 창이 필요하다.
`QA/수동_체크리스트.md` §7에 남겨두었다.

## 새 시나리오 추가하기

```bash
#!/usr/bin/env bash
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../tools/qa_lib.sh"

qa_init "08_이름" "한 줄 설명" "$@"
qa_setup

if qa_should_run 1; then
qa_case "1. 무엇을 확인하는가"
    qa_mkfile "a.txt" "data"
    qa_set_policy "a.txt" "r1|X|X|X|X|X|X|X|deny"
    qa_context --clear
    qa_assert_readable "a.txt" "data"
fi

qa_report
```

쓸 수 있는 단언은 `qa_lib.sh:356` 이하의 `qa_assert_*` 함수들이다.
준비용 함수(`qa_mkdir`/`qa_mkfile`/`qa_set_policy`)는 그 위 "파일 · 정책 준비" 절이다.
**추가했으면 `QA/테스트_매트릭스.md`의 상태도 갱신한다.**
