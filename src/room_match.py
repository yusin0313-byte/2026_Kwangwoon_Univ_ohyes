"""방 조건(room:) 계산 — src/room_match.c 의 파이썬판.

C 와 **함수 단위로 같은 규칙**이다. 한쪽을 바꾸면 다른 쪽도 바꾸고, 테스트도 같은 표를 쓴다
(tests/c/test_room_match.c ↔ tests/test_room_match.py).

  정책 network 칸의 토큰
    room:<이름>~<범위>~<BSSID12자리>=<dBm>;<BSSID>=<dBm>;...
  거리 = 지문과 지금 스캔의 AP 별 세기 차이 평균(절댓값, 30 에서 자름, 없는 쪽은 -90)
  판정 = 거리 ≤ T_in 안 / ≥ T_out 밖 / 사이는 직전 상태 유지

여기에는 C 에 없는 두 가지가 더 있다.
  - RoomJudge : 최근 3회 스캔·지문별 직전 상태를 들고 3상태 판정(auto_run 용. 데몬판은 fuse_passthrough.c)
  - build_fingerprint_token : 최근 스캔들로 지문 토큰을 만든다(api_server 의 방 등록용)

문맥(context)은 GET /api/context 와 같은 dict 다 — {"wifi": [{"bssid", "signal"}...], "updated_at": {"wifi": ...}}
"""

import threading

ROOM_TOKEN_PREFIX = "room:"
ROOM_NAME_MAX_BYTES = 31          # Context 칸과 맞춘 C 의 ROOM_NAME_MAX(32) - 1
ROOM_MAX_APS = 16
ROOM_HISTORY = 3

ROOM_MISSING_DBM = -90             # include/room_match.h 와 같은 값 — 하한(-80) 근처 AP 가 빠질 때 덜 튀게(2026-10-14)
ROOM_DIFF_CAP = 30.0
ROOM_NEW_AP_DBM = -75
ROOM_FLOOR_DBM = -80

# 범위 → (T_in, T_out). 2026-09-30 연구실·집 측정 근거(계획서 "범위" 절)
RANGE_THRESHOLDS = {
    "좁게": (8.0, 12.0),
    "보통": (10.0, 14.0),
    "넓게": (12.0, 16.0),
}
RANGE_ALIASES = {"narrow": "좁게", "normal": "보통", "wide": "넓게"}
DEFAULT_RANGE = "보통"

_NAME_FORBIDDEN = set(",|:~;=\t\r\n")


def bssid_normalize(value):
    """"aa:bb:cc:dd:ee:ff" 또는 "aabbccddeeff" → 소문자 12자리. 형식이 틀리면 None."""
    text = str(value or "").replace(":", "").lower()
    if len(text) != 12 or any(c not in "0123456789abcdef" for c in text):
        return None
    return text


def bssid_is_locally_administered(bssid12):
    """첫 바이트의 로컬 관리 비트(0x02). 이상한 값도 True(세지 않는다)."""
    try:
        return bool(int(str(bssid12)[:2], 16) & 0x02)
    except ValueError:
        return True


def range_name(value):
    """범위 이름 정규화 — 한글 그대로, 영문은 한글로. 모르면 None."""
    text = str(value or "")
    if text in RANGE_THRESHOLDS:
        return text
    return RANGE_ALIASES.get(text)       # C 처럼 대소문자·공백을 그대로 비교한다


def room_name_is_valid(name):
    if not isinstance(name, str) or not name:
        return False
    if len(name.encode("utf-8")) > ROOM_NAME_MAX_BYTES:
        return False
    return not any(c in _NAME_FORBIDDEN for c in name)


def parse_token(token):
    """"room:..." 토큰 → dict(name, range, t_in, t_out, aps={bssid: dbm}). 형식이 틀리면 None."""
    if not isinstance(token, str) or not token.startswith(ROOM_TOKEN_PREFIX):
        return None
    if len(token.encode("utf-8")) - len(ROOM_TOKEN_PREFIX) >= 1024:    # C 버퍼와 같은 상한
        return None
    parts = token[len(ROOM_TOKEN_PREFIX):].split("~")
    if len(parts) != 3:
        return None
    name, raw_range, raw_aps = parts
    if not room_name_is_valid(name):
        return None
    rng = range_name(raw_range)
    if rng is None:
        return None

    aps = {}
    for item in raw_aps.split(";"):
        if item == "":
            continue                  # C 의 strtok_r 처럼 빈 칸은 건너뛴다
        if "=" not in item:
            return None
        raw_bssid, raw_dbm = item.split("=", 1)
        bssid = bssid_normalize(raw_bssid)
        if bssid is None:
            return None
        # C 의 strtol 과 같게 — 앞 공백은 허용, 뒤에 무엇이든 붙으면 거부
        if raw_dbm != raw_dbm.rstrip():
            return None
        try:
            dbm = int(raw_dbm, 10)
        except ValueError:
            return None
        if not -100 <= dbm <= -1:
            return None
        if bssid_is_locally_administered(bssid):
            continue                  # 지문에 넣지 않는다 — 들어 있으면 조용히 뺀다
        if bssid in aps:
            return None               # 같은 BSSID 가 두 번 — 잘못된 토큰(C 와 같다)
        if len(aps) >= ROOM_MAX_APS:
            return None
        aps[bssid] = float(dbm)
    if not aps:
        return None
    t_in, t_out = RANGE_THRESHOLDS[rng]
    return {"name": name, "range": rng, "t_in": t_in, "t_out": t_out, "aps": aps}


def token_name(token):
    """토큰에서 방 이름만 — 화면·API 응답용(지문은 밖으로 내보내지 않는다). 형식이 틀려도 이름 자리는 돌려준다."""
    if not isinstance(token, str) or not token.startswith(ROOM_TOKEN_PREFIX):
        return None
    return token[len(ROOM_TOKEN_PREFIX):].split("~", 1)[0].split("@", 1)[0]


def scan_from_context(context):
    """문맥 dict 의 주변 WiFi → {bssid12: dBm} (로컬 관리 MAC·하한 미만 제외)."""
    scan = {}
    for item in (context or {}).get("wifi", []) or []:
        bssid = bssid_normalize(item.get("bssid"))
        signal = item.get("signal")
        if bssid is None or not isinstance(signal, (int, float)) or signal == 0:
            continue
        if bssid_is_locally_administered(bssid) or signal < ROOM_FLOOR_DBM:
            continue
        scan[bssid] = float(signal)
    return scan


def _median(values):
    ordered = sorted(values)
    n = len(ordered)
    return ordered[n // 2] if n % 2 == 1 else (ordered[n // 2 - 1] + ordered[n // 2]) / 2.0


def scan_median(scans):
    """최근 스캔 목록(최근 것부터, 최대 3개 사용) → AP 별 중앙값. 2개 이상이면 2회 이상 보인 AP 만."""
    scans = list(scans)[:ROOM_HISTORY]
    if not scans:
        return {}
    need = 2 if len(scans) >= 2 else 1
    result = {}
    for scan in scans:
        for bssid in scan:
            if bssid in result:
                continue
            values = [s[bssid] for s in scans if bssid in s]
            if len(values) >= need:
                result[bssid] = _median(values)
    return result


def _capped(a, b):
    return min(abs(a - b), ROOM_DIFF_CAP)


def distance(fingerprint, now):
    """지문(parse_token 결과)과 지금 스캔({bssid: dBm})의 거리."""
    aps = fingerprint["aps"] if fingerprint else {}
    if not aps:
        return ROOM_DIFF_CAP
    now = now or {}
    total, keys = 0.0, 0
    for bssid, fp_dbm in aps.items():
        total += _capped(now.get(bssid, float(ROOM_MISSING_DBM)), fp_dbm)
        keys += 1
    for bssid, dbm in now.items():
        if dbm >= ROOM_NEW_AP_DBM and bssid not in aps:
            total += _capped(dbm, float(ROOM_MISSING_DBM))
            keys += 1
    return total / keys


def next_inside(prev_inside, dist, fingerprint):
    """3상태 — ≤T_in 안(True), ≥T_out 밖(False), 사이는 직전 값."""
    if dist <= fingerprint["t_in"]:
        return True
    if dist >= fingerprint["t_out"]:
        return False
    return bool(prev_inside)


class RoomJudge:
    """최근 3회 스캔과 지문별 직전 상태를 들고 3상태로 판정한다(fuse_passthrough.c 의 daemon_room_judge 와 같다).

    처음 보는 지문은 "밖" 에서 시작한다(fail-close).
    on_judge(fingerprint, inside, info) 를 주면 지문마다 **새 스캔으로 판정할 때 한 번씩** 부른다(로그용).
    info 는 dict 다(BSSID 는 넣지 않는다):
      dist          = 판정에 쓰는 거리(최근 3회 중앙값)
      raw           = 방금 들어온 스캔 하나만의 거리 — 흔들림을 보려고 같이 넘긴다
      changed       = 처음 판정이거나 안/밖이 바뀌었으면 True
      seen / total  = 지문 AP 중 방금 스캔에 보인 수 / 지문 AP 수 — 튀는 게 AP 가 빠져서인지 가른다
      same_as_prev  = 방금 스캔이 직전 스캔과 내용이 완전히 같은가 — 갱신시각만 바뀐 중복 스캔인지 가른다
      stamp         = 방금 스캔의 wifi_updated_at(epoch 초)
    데몬은 바뀔 때만 남기지만, 여기서는 거리가 어떻게 흔들리는지 보려고 스캔마다 남긴다.
    """

    def __init__(self, on_judge=None):
        self._lock = threading.Lock()
        self._history = []          # 최근 것부터
        self._stamp = None
        self._states = {}           # 토큰 → 직전 안/밖
        self._judged_stamp = {}     # 토큰 → 마지막으로 on_judge 를 부른 스캔(같은 스캔으로 두 번 안 부른다)
        self._on_judge = on_judge

    def observe(self, context):
        """새 스캔이면 이력에 넣는다. wifi_updated_at 이 같으면 같은 스캔으로 본다."""
        stamp = ((context or {}).get("updated_at") or {}).get("wifi")
        with self._lock:
            if not stamp or stamp == self._stamp:
                return
            self._history.insert(0, scan_from_context(context))
            del self._history[ROOM_HISTORY:]
            self._stamp = stamp

    def inside(self, token, context):
        fingerprint = parse_token(token)
        if fingerprint is None:
            return False
        self.observe(context)
        with self._lock:
            now = scan_median(self._history)
            first = token not in self._states
            prev = self._states.get(token, False)
            dist = distance(fingerprint, now)
            state = next_inside(prev, dist, fingerprint)
            self._states[token] = state
            # 이 지문을 이 스캔으로 처음 판정하는 것인가 — 감시 주기(10초)가 스캔(15초)보다 짧아 같은 스캔이 반복된다
            new_scan = self._judged_stamp.get(token) != self._stamp
            self._judged_stamp[token] = self._stamp
            latest = self._history[0] if self._history else {}
            info = {
                "dist": dist,
                "raw": distance(fingerprint, latest),
                "changed": first or state != prev,
                "seen": sum(1 for bssid in fingerprint["aps"] if bssid in latest),
                "total": len(fingerprint["aps"]),
                "same_as_prev": len(self._history) >= 2 and self._history[0] == self._history[1],
                "stamp": self._stamp,
            }
        # 콜백은 잠금 밖에서 부른다(출력이 느려도 다른 판정을 붙잡지 않게)
        if self._on_judge is not None and (new_scan or info["changed"]):
            self._on_judge(fingerprint, state, info)
        return state


def build_fingerprint_token(name, rng, scans):
    """최근 스캔(최근 것부터)으로 지문 토큰을 만든다 — 방 등록용.

    막 들어와 누르면 버퍼에 복도 스캔이 섞여 있으므로, **가장 최근 스캔과 비슷한(거리 ≤ T_in) 것만**
    거슬러 올라가며 모은다. 3회가 안 되면 (None, 모은 수) — 호출자가 "등록 중" 으로 두고 다시 시도한다.
    지문 = 모은 스캔의 절반 이상에서 보인 AP 의 평균 세기(안 보인 회차는 ROOM_MISSING_DBM), 센 순으로 최대 16개.
    """
    rng = range_name(rng)
    if rng is None or not room_name_is_valid(name):
        raise ValueError("invalid room name or range")
    scans = [s for s in scans if s]
    if not scans:
        return None, 0

    t_in, _t_out = RANGE_THRESHOLDS[rng]
    reference = {"aps": scans[0], "t_in": t_in}
    chosen = [scans[0]]
    for scan in scans[1:]:
        if distance(reference, scan) > t_in:
            break                       # 여기서부터는 다른 곳에서 잰 스캔
        chosen.append(scan)
    if len(chosen) < 3:
        return None, len(chosen)

    seen = {}
    for scan in chosen:
        for bssid, dbm in scan.items():
            seen.setdefault(bssid, []).append(dbm)
    averaged = {
        bssid: (sum(values) + ROOM_MISSING_DBM * (len(chosen) - len(values))) / len(chosen)
        for bssid, values in seen.items()
        if len(values) * 2 >= len(chosen)
    }
    strongest = sorted(averaged.items(), key=lambda kv: -kv[1])[:ROOM_MAX_APS]
    if not strongest:
        return None, len(chosen)
    aps = ";".join(f"{bssid}={int(round(dbm))}" for bssid, dbm in strongest)
    return f"{ROOM_TOKEN_PREFIX}{name}~{rng}~{aps}", len(chosen)
