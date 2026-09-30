# WiFi 가 안 잡히고 `wpa_cli` 도 안 붙는다

메모리 측정 중 발견. 2026-09-10.
**결론부터: `nmcli networking` 이 `disabled` 였다. `nmcli networking on` 한 줄로 복구된다.**

## 증상

- GNOME 설정에서 **WiFi 항목 자체가 안 보인다**
- `wpa_cli status` → `Failed to connect to non-global ctrl_ifname`
- `sudo wpa_cli status` 도 같은 실패
- `/run/wpa_supplicant/` 디렉터리가 **없다**
- `./test.sh run` 이 매번 이걸 찍는다

```
Starting minimal wpa_supplicant control interface for wlx90de803214ba.
Successfully initialized wpa_supplicant
Failed to open config file '/dev/fd/63', error: No such file or directory
```

## 진단 — 이 순서로 좁힌다

| # | 명령 | 읽는 법 |
|---|---|---|
| 1 | `iw dev` | 인터페이스가 **나오면 드라이버·커널은 정상**. 안 나오면 VM 에 동글이 안 붙은 것 |
| 2 | `rfkill list` | `Soft/Hard blocked: no` 면 차단 아님 |
| 3 | **`nmcli device status`** | **여기가 핵심** |
| 4 | `nmcli networking` | `disabled` 면 원인 확정 |
| 5 | `pgrep -a wpa_supplicant` | PID 가 **하나**고 번호가 낮으면 부팅 때 NM 이 띄운 것. 여러 개거나 번호가 높으면 `test.sh` 가 남긴 잔재다 |

**3번에서 `lo`(루프백)까지 `unmanaged` 로 나오면 개별 장치 문제가 아니다.**
NetworkManager 전체가 관리를 놓은 상태다.

```
DEVICE             TYPE      STATE      CONNECTION
ens33              ethernet  unmanaged  --          ← 유선까지
lo                 loopback  unmanaged  --          ← 루프백까지 = 전체 문제
wlx90de803214ba    wifi      unmanaged  --
```

## 원인

`nmcli networking` 이 `disabled` 였다. 이 상태가 되면 연쇄로 이렇게 된다.

```
networking disabled
  → NM 이 모든 장치를 unmanaged 로 둔다
  → wpa_supplicant 에 인터페이스를 등록하지 않는다
  → /run/wpa_supplicant/ 소켓이 안 생긴다
  → wpa_cli 가 못 붙는다 (root 로도)
  → GUI 에도 WiFi 가 안 보인다
```

**CAAFS 코드가 끈 것이 아니다.** `nmcli networking off` 는 프로젝트 어디에도 없다
(`test.sh` 에는 `nmcli` 자체가 없고, `Detector_test.sh` 에 있는 것은 켜는 명령이다).
GUI 에서 껐거나 VM 을 정지·재개하면서 그렇게 된 것으로 보인다.

## 해결

```bash
nmcli networking on
```

확인:

```bash
nmcli device status              # wifi 가 disconnected 로 바뀐다
ls -ld /run/wpa_supplicant/      # 생긴다 (drwxr-x--- root root)
sudo wpa_cli status              # wpa_state=DISCONNECTED
```

WiFi 접속까지 하려면 `nmcli device wifi connect <SSID> password <비번>`.

## 같이 드러난 것 — `test.sh` 의 `prepare_wifi_cli` 는 한 번도 동작한 적이 없다

정상 상태에서도 이렇다.

```
wpa_cli status        → Permission denied        ← 일반 사용자
sudo wpa_cli status   → wpa_state=DISCONNECTED   ← root 는 된다
```

`/run/wpa_supplicant/` 가 `drwxr-x--- root root` 라 일반 사용자는 못 들어간다.
그런데 `test.sh:80` 은 sudo 없이 확인한다.

```bash
if wpa_cli status >/dev/null 2>&1; then      # ← 항상 실패
    log "wpa_cli is already available."       # ← 이 줄이 로그에 한 번도 안 나온다
    return
fi
sudo wpa_supplicant -B -i "$wifi_if" -c <(printf 'ctrl_interface=...')   # :86
```

**멀쩡히 돌고 있는 `wpa_supplicant` 를 못 보고 매번 새로 띄우려 한다.**
게다가 그 폴백도 실패한다 — `sudo` 는 보안상 fd 3번 이상을 닫으므로
프로세스 치환 `<(...)` 이 만드는 `/dev/fd/63` 이 자식에게 안 넘어간다.

`Claude/0816_1/test.sh`, `Claude/0818_1/test.sh` 백업본을 비교해 보면 이 두 줄이 지금과
글자 그대로 같다 — **8월부터 계속 실패해 왔다.** `wifi_detector` 는 `wpa_cli` 가 실패해도
죽지 않으므로(`detector/wifi_detector.c:448` 루프 계속) 창은 뜨고 TUI 도 나온다.
그래서 "되고 있다" 고 보이기 쉽다. WiFi 목록만 비어 있을 뿐이다.

고칠 지점 두 곳:

```bash
# 1) 확인을 sudo 로 — CLAUDE.md 에도 "wifi_detector 만 wpa_cli 때문에 sudo 필요"라고 적혀 있다
if sudo wpa_cli status >/dev/null 2>&1; then

# 2) 폴백은 임시 파일로
conf="$(mktemp)"; printf 'ctrl_interface=/var/run/wpa_supplicant\n' > "$conf"
sudo wpa_supplicant -B -i "$wifi_if" -c "$conf"; rm -f "$conf"
```

`Run_All.sh:150-157` 에 주석으로 남아 있는 수동 절차가 정확히 2번 방식이다(임시 파일 사용).

## 헛짚기 쉬운 곳

- **`/dev/fd/63` 에러만 보고 프로세스 치환 탓으로 끝내면 안 된다.** 그건 결과이고,
  애초에 `networking disabled` 라 소켓이 없는 것이 원인이었다.
- **`iw dev` 가 나온다고 정상이 아니다.** 드라이버 계층과 NM 계층은 별개다.
- USB 동글을 뺐다 꽂으면 `ifindex` 가 올라가며 `wlan0 → wlx...` 이름 변경 로그가 남는다
  (`journalctl -u NetworkManager -b | grep -i wlx`). 이건 정상 동작이지 원인이 아니다.
- **`-u`(D-Bus 모드)라서 소켓을 안 만드는 것이 아니다.** 관리할 인터페이스가 등록돼야 만든다.
  이번에도 `networking on` 전후로 PID 가 928 그대로였고, 프로세스는 안 바뀐 채
  `/run/wpa_supplicant/` 만 새로 생겼다.
