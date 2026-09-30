# `bt_detector_dbus` 가 시간당 60 kB 씩 샌다

6시간 측정(S3)에서 발견. 2026-09-11.
**원인: `detector/bt_detector_dbus.c` 의 GVariant 포맷이 `o` 였다. `&o` 여야 한다.**
(2026-09-11 수정 완료 — 지금은 `&o` 이고 주석이 붙어 있다. 주석 3줄이 들어가면서
아래 줄번호는 전부 3씩 밀렸다: `343→346`, `386→389`, `423→426`)

## 증상

6시간 관찰에서 `bt_detector` 만 계속 늘었다. 30분 간격 PSS(kB):

```
1293 1373 1417 1442 1442 1454 1474 1482 1486 1558 1578 1654
```

**6시간에 +361 kB.** 평평해지는 구간이 없다.
같은 시간 `caafs_daemon` 은 `1001` 이 12번 똑같았고(변화 0), 나머지도 전부 고정이었다.
전체 증가(75.8 kB/시간)의 대부분이 이 하나다.

## 어떻게 찾았나

1. `bash mem/mem.sh report s3` 에서 시간당 증가량이 양수(75.8 kB/시간)로 나왔다
2. **CSV 에서 프로세스별 시간 추이를 봤다.** 이게 결정적이다 —
   합계만 보면 누수인지 부하 차이인지 구분이 안 된다.

   ```bash
   awk -F, '$2=="caafs_daemon"{print $4}' mem/out.0910_2328/s3.csv | awk 'NR%30==1'
   awk -F, '$2=="bt_detector"{print $4}'  mem/out.0910_2328/s3.csv | awk 'NR%30==1'
   ```

   - **평평하면** 캐시·버퍼가 한 번 차고 유지되는 것 → 누수 아님 (`caafs_daemon`)
   - **계속 우상향이면** 진짜 의심 (`bt_detector`)
3. GLib 할당·해제를 전수 확인했다.

   ```bash
   grep -n "g_variant_get\|g_variant_lookup\|_unref\|g_free\|g_strdup" detector/bt_detector_dbus.c
   ```

   `unref` 는 전부 짝이 맞았다. 남은 것이 `g_variant_get` 의 **포맷 문자열**이었다.

## 원인

```c
/* detector/bt_detector_dbus.c:341-343  on_interfaces_added() */
const gchar *path;
GVariant *iface_dict;
g_variant_get(params, "(o@a{sa{sv}})", &path, &iface_dict);
//                     ↑ & 가 없다
```

| 포맷 | 받는 타입 | 해제 |
|---|---|---|
| `o` | `gchar **` | **새로 복사된다. `g_free()` 필요** |
| `&o` | `const gchar **` | 참조일 뿐. 해제 불필요 |

`o` 로 받아 놓고 `g_free(path)` 가 없다. 변수가 `const gchar *` 로 선언된 것을 보면
원래 `&o` 를 쓰려던 것이다. **같은 파일의 다른 곳은 전부 참조형이라 여기만 어긋나 있다.**

```c
:386   g_variant_get(params, "(&s@a{sv}@as)", ...)    ← &s
:423   g_variant_get(params, "(&o@as)", &path, ...)   ← &o
:343   g_variant_get(params, "(o@a{sa{sv}})", ...)    ← 여기만 o
```

**수량도 맞는다.** D-Bus 경로(`/org/bluez/hci0/dev_XX_XX_XX_XX_XX_XX`)가 38바이트,
할당 단위로 올리면 40~48바이트다.

```
361 kB ÷ 40 B ≈ 9,000회 누수
21,600초 ÷ 9,000 ≈ 2.4초마다 한 번
```

`InterfacesAdded` 는 장치가 발견될 때마다 오고, 같은 장치도 사라졌다 나타나면 다시 온다.
스캔 중이면 이 빈도가 타당하다.

## 해결

`&` 한 글자를 넣는다.

```c
g_variant_get(params, "(&o@a{sa{sv}})", &path, &iface_dict);
```

`path` 는 `params` 가 살아 있는 동안 유효하고, 함수 안에서 `extract_mac()` 으로 복사만 하므로
안전하다. `g_free(path)` 를 넣는 방법도 있지만 early return(`:347`)이 있어 두 군데에 넣어야
하고 다른 함수와 일관성도 깨진다.

```bash
make -C detector clean && make -C detector     # 헤더 의존성이 없어 clean 이 필요하다
```

## 영향

하루 1.4 MB, 일주일 10 MB, 한 달 43 MB. **시연 시간(수십 분)에는 드러나지 않는다.**
6시간을 돌려야 보이는 크기라 그동안 아무도 못 봤다.

## 헛짚기 쉬운 곳

- **`report` 의 시간당 증가량만 보면 안 된다.** 부하 수준 차이와 누수가 섞인다.
  `caafs_daemon` 도 S1(729) 대비 S3(1001) 가 272 kB 높았지만, 추이를 보니 6시간 내내
  1001 고정이었다 — 경부하가 계속 돌아서 생긴 정상 차이였다.
- `unref` 짝만 확인하고 넘어가면 못 찾는다. **포맷 문자열의 `&` 유무**가 진짜 원인이었다.
