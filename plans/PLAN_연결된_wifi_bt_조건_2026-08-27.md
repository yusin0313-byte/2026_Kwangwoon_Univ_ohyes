# 연결된 WiFi·블루투스를 정책 조건으로

## 1. 지금 상태 — 절반은 이미 된다

| 조건 | 데몬 | API·미리보기 | 웹 UI |
|---|---|---|---|
| 연결된 WiFi | ✅ `network` 의 `connected_wifi:<bssid>` | ✅ | ✅ 드롭다운에 나온다 |
| 연결된 BT | ❌ **안 본다** | 🟥 `bt` 값에 **섞어서** 본다 | ❌ 목록에 없다 |

**연결된 WiFi 는 손댈 것이 없다.**

**연결된 BT 는 지금 데몬과 API 가 어긋난다.** `api_server.py:1040` 과
`external_app.py:564` 는 연결된 BT 의 MAC 을 주변 BT 목록에 합쳐서 `bt` 조건으로 매칭하는데,
데몬(`policy_eval.c` `bt_matches()`)은 **주변 스캔 목록만** 본다.
→ 연결돼 있지만 스캔에 안 잡힌 기기로 정책을 걸면 **웹 UI 는 "지금 적용 중"이라고 표시하는데
데몬은 안 막는다.**

## 2. 고칠 것

### 2-1. `bt_matches()` 에 연결된 BT 를 합치는 안 — 쓰지 않는다

데몬의 `bt_matches()` 가 `connected_bt[]` 도 보게 하면 8줄로 어긋남이 사라진다. 다만
**주변에 보이는 것과 연결된 것이 한 조건으로 뭉쳐** 구분해 걸 수 없다. 그래서 2-2 로 간다.

### 2-2. 연결된 BT 를 따로 건다 (채택, ~25줄)

`connected_wifi:` 와 짝이 되도록 **`network` 필드에 `connected_bt:<mac>`** 을 넣는다.
필드 수는 그대로라 정책 포맷은 안 바뀐다.

```
bt 필드                     주변에 보이기만 해도 매칭  (지금 그대로)
network 의 connected_bt:    실제로 연결됐을 때만 매칭  (신설)
```

| 파일 | 하는 일 |
|---|---|
| `src/policy_eval.c` | `network_matches()` 에 `connected_bt:<mac>` 비교 추가 (`connected_wifi` 바로 옆) |
| `src/backend/api_server.py` | `network_values` 에 `connected_bt:<mac>` 추가하고, **`bt_values` 에 연결된 BT 를 합치던 줄을 뺀다**(`:1040`) |
| `src/external_app.py` | 같은 두 가지(`:564`, `:578`) |
| `src/frontend/src/App.jsx` | `networkOptions` 에 연결된 BT 항목 추가 (`:544`) |

**`bt_values` 에서 빼는 것이 이 작업의 핵심이다.** 지금은 연결된 BT 가 주변 BT 에 섞여 있어
데몬과 판정이 어긋난다(§1). 빼면 `bt` = 주변, `connected_bt:` = 연결됨 으로 세 곳이 같아진다.

### 웹 UI 는 이름으로, 정책에는 MAC 으로

`GET /api/context` 의 `connected_bt` 는 `mac`·`name`·`rssi`·`last_seen` 을 이미 내려준다.
주변 BT 드롭다운(`App.jsx:675`)과 같은 방식으로 쓴다.

```jsx
label: item.name ? `${item.name} (${item.mac})` : item.mac   // 이름이 없으면 MAC
value: `connected_bt:${item.mac}`                            // 저장되는 값
```

**정책에는 MAC 만 넣는다.** 이름은 기기에서 바꿀 수 있고 BlueZ 가 못 주는 경우도 있으며,
데몬은 이름을 아예 보지 않는다 — 화면 표시용이다.

### 나중에: 독립 필드로 옮긴다

`network` 를 쓰는 것은 **지금 최소 수정이기 때문**이지 그게 제자리라서가 아니다.
조건이 늘어나면 `connected_bt` 를 **정책 포맷의 독립 필드**로 빼는 편이 읽기 쉽다.

미루는 이유 — 포맷이 **필드 개수로 버전을 판별**한다. `policy_eval.c:202` 가 파이프를
10개까지만 자르고 `part_count >= 9 / >= 10` 으로 정식·option 여부를 가른다. 필드를 늘리면
파서 세 곳의 분기, 하위 호환(4/6/7/8필드), `format_policy_string()`, 프론트 폼,
그리고 "11필드는 10필드로 잘라 처리한다"를 고정한 테스트(`D11-3`)까지 함께 움직인다.

옮길 때 할 일: 11번째 필드 신설 → 파서 3곳 분기 확장 → 직렬화·프론트 → 기존 정책은
`network` 의 `connected_bt:` 를 읽어 새 필드로 옮기는 하위 호환 한 겹.

### 신호 세기는 나중에 — 문법만 막아두지 말 것

지금은 MAC 만 본다. 나중에 "가까이 있을 때만" 을 넣으려면 임계값이 필요한데,
**MAC 자체가 콜론을 쓰므로 `connected_bt:<mac>:<rssi>` 는 못 쓴다.** 구분자를 다르게 잡는다.

```
connected_bt:11:22:33:44:55:66          지금 — 연결만 보면 된다
connected_bt:11:22:33:44:55:66@-70      나중 — RSSI 가 -70 이상일 때만
```

파싱은 `connected_bt:` 접두어를 떼고 **`@` 가 있으면 뒤를 임계값으로** 읽으면 된다.
지금 구현에서 `@` 를 쓰지 않는 것 외에 미리 할 일은 없다.
## 3. 검증

- C 단위: 연결된 BT 만 있고 주변 스캔이 비었을 때 — `connected_bt:` 는 매칭되고
  **`bt` 조건은 매칭되지 않아야 한다**(둘이 갈라졌다는 확인)
- Python: `policy_matches_now()` 가 데몬과 같은 판정을 내는가
- `QA/tools/fake_context.py` 는 `--connected-bt` 를 이미 지원한다 —
  주변 BT 없이 연결된 BT 만 주입해 데몬·API 판정을 맞춰 본다
- `QA/테스트_매트릭스.md` 에 항목 추가, `CLAUDE.md` 정책 포맷의 `network` 조건에 `connected_bt:` 추가

## 4. 이걸로 만드는 시연

**시간으로 열고, 블루투스를 끊어서 닫는다.**

```
정책  auto_run + auto_close
      start/end        = 시연 시각 (분 단위로 좁게)
      network          = connected_bt:<이어폰 MAC>
```

조건은 AND 라 **시간 안 + BT 연결됨** 일 때 파일이 열리고, 이어폰을 끄면 그 자리에서 닫힌다.
시간 조건이 분 단위라 시연 중 원하는 순간을 잡을 수 있고, `.pptx` 는 UNO 가 저장 후 닫는다.

---

## 5. 구현 기록 (2026-08-27)

| 파일 | 한 일 |
|---|---|
| `src/policy_eval.c` | `network_matches()` 에 `connected_bt:<mac>` 순회 추가. **MAC 이 비었는지로 목록 끝을 판단**한다(연결 기기는 rssi 가 0 일 수 있다) |
| `src/backend/api_server.py` | `network_values` 에 `connected_bt:` 추가, `bt_values` 에 연결 BT 를 섞던 줄 제거 |
| `src/external_app.py` | 같은 두 가지 |
| `src/frontend/src/App.jsx` | `networkOptions` 에 연결된 BT 항목(이름 표시 / MAC 저장), `useMemo` 의존성에 `context.connected_bt` 추가 |
| `tests/c/test_fuse_policy.c` | `test_connected_bt_is_separate_from_scanned_bt()` — `connected_bt:` 는 잡히고 `bt` 는 안 잡히는지, 끊기면 풀리는지 |
| `tests/test_api_server.py` | 같은 항목 |

문서: `CLAUDE.md` 정책 포맷의 `network` 조건, `QA/테스트_매트릭스.md` `D13` 신설(111항목).
