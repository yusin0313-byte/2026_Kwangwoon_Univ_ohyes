# mem/ — 메모리 사용량 측정

계획서: `plans/PLAN_메모리사용량측정_2026-09-08.md`
수집기: `mem.sh` (결과는 `mem/out/` 에 쌓인다)

`mem.sh` 는 **재기만 한다.** 스택을 띄우는 것과 부하를 만드는 건 사람이 하고,
그 상태에서 명령을 부른다.

## 시작 전 (한 번만)

```bash
findmnt /tmp       # tmpfs 라고 나오면 fio 로 쓴 파일이 메모리를 먹는다 → 백킹 위치를 옮길 것
sudo swapoff -a    # 측정 다 끝나면 sudo swapon /swapfile
bash -n mem/mem.sh # 문법 확인
```

수집기는 **root 로 돌린다** — `/proc/slabinfo` 가 root 전용이고, `wifi_detector` 가
sudo 로 떠 있어서 그 값을 읽으려면 권한이 필요하다.
**`caafs_daemon` 자체는 일반 사용자로 띄운다.** root 로 띄우면 정책 저장이 전부 실패한다.

## 한 회차 순서

| # | 사람이 하는 것 | 부를 명령 |
|---|---|---|
| 1 | 스택이 꺼져 있는 상태 | `bash mem/mem.sh s0` |
| 2 | | `bash mem/mem.sh slab mount_before` |
| 3 | | `bash mem/mem.sh uno` ← "없음"이 나와야 정상 |
| 4 | `./test.sh run` 으로 기동 | |
| 5 | | `bash mem/mem.sh uno` ← 이번엔 값이 나온다. 3번과의 차이가 soffice 몫 |
| 6 | | `bash mem/mem.sh shm` (첫 회만) |
| 7 | | `bash mem/mem.sh s1` ← 워밍업 기다렸다가 5분 |
| 8 | | `bash mem/mem.sh slab s1_end` |
| 9 | BT 많은 곳에서 USB 꽂았다 빼기 + `fio`(마운트 위에서) | `bash mem/mem.sh s2 300` |
| 10 | 부하가 **아직 도는 중에** | `bash mem/mem.sh slab s2_during` ← `fuse_request` 는 여기서만 보인다 |
| 11 | 부하 끝난 뒤 | `bash mem/mem.sh slab s2_end` |
| 12 | | `bash mem/mem.sh reset` ← 스택 정지 + soffice 정리 |
| 13 | | `bash mem/mem.sh mem after_stop` ← 1번 값으로 돌아왔는지 |

**1~13 을 3회 반복**한다. 회차마다 `reset` 을 빼먹으면 안 된다.

그 밖에 따로 한 번씩:

```bash
bash mem/mem.sh baseline    # 빈 Flask 앱 값 (api_server 에서 뺄 몫)
bash mem/mem.sh s3          # 6시간. 1회만
bash mem/mem.sh report s3
```

`caafs_daemon` 을 `-s -d` 없이 띄운 상태로 **S2 를 한 번 더** 재면 작업 스레드가 쓰는 몫이
나온다. `-s` 가 붙어 있으면 스레드가 아예 안 생겨서 차이가 안 보인다.

## 스크립트가 못 하는 것 — 사람이 봐야 한다

| 항목 | 어떻게 |
|---|---|
| `auto_close` 계단 | `.pptx` 에 `auto_run` + `auto_close` 정책을 걸고, 문맥을 맞춰 열리게 했다가 벗어나서 닫히게 한다. 그 전후로 `external_app` 값을 비교한다. `.pptx` 를 처음 닫을 때 UNO 모듈이 올라오면서 한 번 오르고 안 내려온다 |
| Nautilus 확장 | 확장을 뺐다 넣었다 하면서 `nautilus -q` 로 재시작하고 Nautilus 값을 비교한다. 창 1개, 같은 폴더, 썸네일 다 뜬 뒤. 3회 |

## 결과 보기

```bash
bash mem/mem.sh report s1
```

프로세스별 중앙값·최댓값·샘플 수와 합계가 나온다.
`wpa_cli` 는 감지기가 5초마다 잠깐 띄우는 자식이라 표에는 나오지만 합계에서 뺀다.

**`SwapPss` 경고가 뜨면 그 회차는 버린다** — 스왑이 다시 켜졌다는 뜻이고,
그러면 6시간 결과를 평소 값과 비교할 수 없다.

`report s3` 는 시간당 증가량까지 낸다. **양수라고 바로 누수는 아니다** —
프로그램이 다 쓴 메모리를 OS 에 바로 안 돌려주는 경우가 흔하다.
스택을 평소 상태로 되돌린 뒤 `s1` 값과 같은지 봐야 확정된다.
