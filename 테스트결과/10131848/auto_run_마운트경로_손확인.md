# auto_run 마운트 경로(N2) — 손 확인 원문 (2026-10-13 18:48~19:01, 우분투 VM, `./test.sh run`)

관련: `QA/수동_체크리스트.md` §7-5, 매트릭스 `H21`~`H23`·`E33`. 문맥 조건은 프로세스 `/usr/bin/gnome-calculator`(켜면 진입, 끄면 이탈).
첫 실행은 VM 의 `test.sh` 가 옛 버전이라 `[경고] CAAFS_MOUNT_DIR 이 없다` 가 떴고, `test.sh` 를 옮긴 뒤 아래로 다시 했다.

## 결과 요약 (사용자 확인)

| 항목 | 결과 |
|---|---|
| 1. `auto_run` 만 건 `t1.pptx` — 마운트로 열림, 수정·Ctrl+S 후 창 유지·정책 유지 | 통과. `[POLICY_KEEP] … to=/t1.pptx` |
| 2. `auto_run`+`auto_close` + `deny mismatch` — `t2.pptx`·`t2.docx` 수정 후 저장 없이 이탈 | 통과. 대화상자 없이 닫힘, 정책 두 줄 유지, 잠금 파일 없음, 다시 열면 수정 반영 |
| 3. `auto_run` + `read_only`(같은 조건) — `t3` | 통과. 열 때 `read_only_BLOCK` 팝업 + LibreOffice 가 "읽기 전용 / 사본 열기 / 알림 / 닫기" 를 묻는다. 읽기 전용으로 열면 수정 불가. 사본 열기는 원본과 별개 새 문서라 수정 가능 |

## external_app 터미널

```
[*] auto_run 문서는 마운트 경로로 연다: /tmp/fuse_mount

[*] 시스템 부팅: '/tmp/fuse_root' 하위 폴더 전수 스캔 시작...
[*] 초기화 완료: 총 0개의 자동 실행(auto_run) 대기 중

[*] 외부 에이전트가 /tmp/caafs_ext_sock 에서 보안 신호를 대기 중입니다...
[auto_run] context matched, opening: /tmp/fuse_root/t1.pptx
[auto_save] no changes: /tmp/fuse_root/t1.pptx
[auto_save] policy restored: /tmp/fuse_root/t1.pptx
[auto_close] UNO closing: /tmp/fuse_root/t1.pptx
[auto_close] UNO closed: /tmp/fuse_root/t1.pptx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t1.pptx
[auto_run reset] /tmp/fuse_root/t1.pptx
[auto_run] context matched, opening: /tmp/fuse_root/t2.pptx
[auto_run] context matched, opening: /tmp/fuse_root/t1.pptx
[auto_save] saving to backing: /tmp/fuse_root/t2.pptx
[auto_save] saved: /tmp/fuse_root/t2.pptx
[auto_save] modified after store: False
[auto_save] policy restored: /tmp/fuse_root/t2.pptx
[auto_close] UNO closing: /tmp/fuse_root/t2.pptx
[auto_close] UNO closed: /tmp/fuse_root/t2.pptx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t2.pptx
[auto_run reset] /tmp/fuse_root/t2.pptx
[auto_save] no changes: /tmp/fuse_root/t1.pptx
[auto_save] policy restored: /tmp/fuse_root/t1.pptx
[auto_close] UNO closing: /tmp/fuse_root/t1.pptx
[auto_close] UNO closed: /tmp/fuse_root/t1.pptx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t1.pptx
[auto_run reset] /tmp/fuse_root/t1.pptx
[수신 정상] OP: DENY_ACCESS | PATH: /t2.pptx
[auto_run] context matched, opening: /tmp/fuse_root/t1.pptx
[auto_run] context matched, opening: /tmp/fuse_root/t2.docx
[auto_save] no changes: /tmp/fuse_root/t2.docx
[auto_save] policy restored: /tmp/fuse_root/t2.docx
[auto_close] UNO closing: /tmp/fuse_root/t2.docx
[auto_close] UNO closed: /tmp/fuse_root/t2.docx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t2.docx
[auto_run reset] /tmp/fuse_root/t2.docx
[auto_save] no changes: /tmp/fuse_root/t1.pptx
[auto_save] policy restored: /tmp/fuse_root/t1.pptx
[auto_close] UNO closing: /tmp/fuse_root/t1.pptx
[auto_close] UNO closed: /tmp/fuse_root/t1.pptx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t1.pptx
[auto_run reset] /tmp/fuse_root/t1.pptx
[auto_run] context matched, opening: /tmp/fuse_root/t2.docx
[auto_run] context matched, opening: /tmp/fuse_root/t1.pptx
[auto_save] saving to backing: /tmp/fuse_root/t2.docx
[auto_save] saved: /tmp/fuse_root/t2.docx
[auto_save] modified after store: False
[auto_save] policy restored: /tmp/fuse_root/t2.docx
[auto_close] UNO closing: /tmp/fuse_root/t2.docx
[auto_close] UNO closed: /tmp/fuse_root/t2.docx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t2.docx
[auto_run reset] /tmp/fuse_root/t2.docx
[auto_save] no changes: /tmp/fuse_root/t1.pptx
[auto_save] policy restored: /tmp/fuse_root/t1.pptx
[auto_close] UNO closing: /tmp/fuse_root/t1.pptx
[auto_close] UNO closed: /tmp/fuse_root/t1.pptx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t1.pptx
[auto_run reset] /tmp/fuse_root/t1.pptx
[auto_run] context matched, opening: /tmp/fuse_root/t2.docx
[auto_run] context matched, opening: /tmp/fuse_root/t1.pptx
[auto_save] no changes: /tmp/fuse_root/t2.docx
[auto_save] policy restored: /tmp/fuse_root/t2.docx
[auto_close] UNO closing: /tmp/fuse_root/t2.docx
[auto_close] UNO closed: /tmp/fuse_root/t2.docx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t2.docx
[auto_run reset] /tmp/fuse_root/t2.docx
[auto_save] no changes: /tmp/fuse_root/t1.pptx
[auto_save] policy restored: /tmp/fuse_root/t1.pptx
[auto_close] UNO closing: /tmp/fuse_root/t1.pptx
[auto_close] UNO closed: /tmp/fuse_root/t1.pptx
[auto_close] LibreOffice document handled by UNO: /tmp/fuse_root/t1.pptx
[auto_run reset] /tmp/fuse_root/t1.pptx
```

`[수신 정상] OP: DENY_ACCESS | PATH: /t2.pptx` — 이탈 직후 자동 닫기 전(최대 10초) 사이에 LibreOffice 가 마운트 쪽 `t2.pptx` 에
접근하다 `deny` 에 막힌 것으로 보인다. 저장·닫기 결과에는 영향 없음.

## 터미널 확인

```
[18:53:23] ohyes@ohyes-virtual-machine:~/2026_Kwangwoon_Univ_ohyes$ B=/tmp/fuse_root/t1.pptx; stat -c %i "$B"; getfattr -n user.cafs.policy "$B"
grep POLICY_KEEP fuse_log.txt | tail -3
1619231
getfattr: Removing leading '/' from absolute path names
# file: tmp/fuse_root/t1.pptx
user.cafs.policy="t1_pptx_mv6i31q3|X|X|X|X|/usr/bin/gnome-calculator|X|X|auto_run|true|mode:match"

[2026-10-13 18:52:32] pid = 37714 [POLICY_KEEP] from=/lu37195a2sqq.tmp to=/t1.pptx size=79
```

```
[18:58:14] ohyes@ohyes-virtual-machine:~$ rm /tmp/fuse_mount/t3.pptx 
[18:58:19] ohyes@ohyes-virtual-machine:~$ rm /tmp/fuse_mount/t2.pptx 
[18:58:32] ohyes@ohyes-virtual-machine:~$ getfattr -n user.cafs.policy /tmp/fuse_root/t2.docx      # 두 줄 다 남았나
getfattr: Removing leading '/' from absolute path names
# file: tmp/fuse_root/t2.docx
user.cafs.policy="t2_pptx_mv6i31q3123|X|X|X|X|/usr/bin/gnome-calculator|X|X|auto_run|true|mode:match\012t2_pptx_mv98|X|X|X|X|/usr/bin/gnome-calculator|X|X|deny|false|mode:mismatch"

[19:01:26] ohyes@ohyes-virtual-machine:~$ ls -a /tmp/fuse_root | grep lock                         # 아무것도 없어야 함
[19:01:34] ohyes@ohyes-virtual-machine:~$ 
```

(18:58:05 `rm /tmp/fuse_mount/t2.pptx` 가 `Permission denied` — 계산기가 꺼져 `deny mismatch` 가 걸린 상태였다. 의도대로)

## 남은 것

- `.docx` 를 **직접 Ctrl+S** 했을 때의 `[POLICY_KEEP]`(E33)은 이번에 안 봤다 — `.pptx`(t1)만 확인
- UNO 타임아웃(15초)은 실제로 걸린 적이 없다 — 단위 테스트로만 확인

## 추가 — `read_only` 문서를 "사본 열기" 후 같은 이름으로 덮어쓰기 (19:20~19:24)

LibreOffice "사본 열기" → 수정 → 다른 이름으로 저장(기본 형식이라 `t3.odt`) → `mv t3.odt t3.docx`.

| 시점 | 계산기 | `mv` 결과 | 정책 |
|---|---|---|---|
| 19:20:09 | 꺼짐 (`read_only` 미적용) | 성공 — 수정본이 원본 자리를 대체 | 두 줄 유지(`rename_keep_policy()` 가 옮김 — 의도된 부수 효과) |
| 19:23:58 | 켜짐 (`read_only` 적용) | `Permission denied` | 유지, inode `1619229` 그대로 |

```
[19:21:06] ohyes@ohyes-virtual-machine:~$ stat -c %i /tmp/fuse_root/t3.docx; getfattr -n user.cafs.policy /tmp/fuse_root/t3.docx
1619229
getfattr: Removing leading '/' from absolute path names
# file: tmp/fuse_root/t3.docx
user.cafs.policy="t3_docx_mv981|X|X|X|X|/usr/bin/gnome-calculator|X|X|auto_run|false|mode:match\012t3_docx_mv98133|X|X|X|X|/usr/bin/gnome-calculator|X|X|read_only|mode:match"

[19:23:41] ohyes@ohyes-virtual-machine:~/2026_Kwangwoon_Univ_ohyes$ mv /tmp/fuse_mount/t3.odt /tmp/fuse_mount/t3.docx
mv: cannot move '/tmp/fuse_mount/t3.odt' to '/tmp/fuse_mount/t3.docx': Permission denied
[19:23:58] ohyes@ohyes-virtual-machine:~/2026_Kwangwoon_Univ_ohyes$ grep -E "BLOCK.*t3.docx" fuse_log.txt | tail -5
[2026-10-13 19:23:16] pid = 37714 [BLOCK] Write open attempt to read-only file path=/t3.docx
[2026-10-13 19:23:16] pid = 37714 [BLOCK] Write open attempt to read-only file path=/t3.docx
[2026-10-13 19:23:19] pid = 37714 [BLOCK] Write open attempt to read-only file path=/t3.docx
[2026-10-13 19:23:20] pid = 37714 [BLOCK] Write open attempt to read-only file path=/t3.docx
[2026-10-13 19:23:58] pid = 37714 [BLOCK] op=rename_to path=/t3.docx status=3 action=READ_ONLY_MODE
```

→ `read_only` 가 적용 중이면 같은 이름 덮어쓰기(`rename_to`)가 막힌다. 조건 밖에서는 덮어쓸 수 있고(설계대로), 그때도 정책은 새 파일로 옮겨진다.
