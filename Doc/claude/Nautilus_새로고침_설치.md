# Nautilus 자동 새로고침 확장 — 설치·확인

`caafs_refresh.py` 는 GNOME 파일(Nautilus) 파이썬 확장이다. FUSE 데몬이 문맥이 바뀔 때
`/tmp/caafs.sock` 으로 `"r"` 을 보내면, 마운트 아래를 보고 있는 창을 다시 읽는다.

## 설치

`bash SETUP.sh` 가 자동으로 한다. 손으로 하려면:

```bash
mkdir -p ~/.local/share/nautilus-python/extensions
cp src/caafs_refresh.py ~/.local/share/nautilus-python/extensions/
nautilus -q          # Nautilus 를 완전히 끄고 다시 열어야 확장을 읽는다
nautilus &
```

`python3-nautilus` 패키지가 있어야 한다(`SETUP.sh` 가 설치).

## 확인

1. `./test.sh run` 으로 스택을 띄운다.
2. Nautilus 로 마운트 위치(`/tmp/fuse_mount`)에 들어간다. 터미널에 `nautilus` 를 직접 띄웠다면
   `[caafs] get_widget: file:///tmp/fuse_mount` 가 찍혀야 확장이 붙은 것이다.
3. 신호를 손으로 보내 창이 새로고침되는지 본다.

   ```bash
   echo -n r | nc -uU /tmp/caafs.sock    # 보낸 뒤 Ctrl+C
   ```

`Nautilus-Share-Message: … net usershare info … failed` 는 공유 기능 경고라 무관하다.
