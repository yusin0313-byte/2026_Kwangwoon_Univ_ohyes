#!/usr/bin/env bash
#
# wifi_survey.sh — "WiFi 로 방 안/밖이 갈리는가" 를 현장에서 재는 도구
#
# QA-LEVEL: L4 (실제 WiFi 인터페이스 + 사람이 장소를 옮겨야 함)
# QA-WHAT:  plans/PLAN_wifi_방단위구분_2026-09-20.md 0단계.
#           방 안·복도·옆방에서 스캔해 "신호 센 위 W개" 가 장소마다 달라지는지 본다
# QA-NEEDS: wpa_supplicant 가 관리하는 무선 인터페이스, sudo, python3
# QA-RUN:   sudo bash QA/tools/wifi_survey.sh scan inside   (장소마다 한 번씩)
#           bash QA/tools/wifi_survey.sh report
#
# 무엇을 판단하나
#     계획의 판정식은 "(지금 위 W개) ∩ (등록된 N개) 개수 >= K, K = min(N,3)" 이다.
#     이게 쓸모 있으려면
#         방 안   → 거의 매번 통과
#         복도·옆방 → 거의 매번 차단
#     이어야 한다. 이 스크립트는 코드를 한 줄도 안 고치고 그걸 미리 재 본다.
#
#         [방 안 10회] ──┐
#         [복도 10회]  ──┼─→ .csv ─→ report ─→ 장소별 통과율 / W 별 비교 / 결론
#         [옆방 10회]  ──┘
#
# 감지기·데몬·공유 메모리는 건드리지 않는다. wpa_cli 를 직접 부른다.
# wifi_detector 가 떠 있어도 되지만, 둘 다 scan 을 요청하므로 가능하면 끄고 잰다.
#
# 사용
#     sudo bash QA/tools/wifi_survey.sh scan <장소> [횟수=10]
#         <장소> 는 영문·숫자·_- 만. 기준 장소(등록할 방)는 반드시 inside 로 둔다.
#         예) inside, hall, next, next2
#     bash QA/tools/wifi_survey.sh report [W=5]
#     bash QA/tools/wifi_survey.sh fingerprint [방안장소...]  # 세기 지문 판정 (기본 inside)
#     bash QA/tools/wifi_survey.sh clean              # 결과 전부 지움
#
# 환경변수
#     WIFI_IF        wpa_cli -i 로 넘길 인터페이스 (없으면 wpa_cli 기본값 —
#                    wifi_detector 와 같은 동작)
#     SURVEY_DIR     결과 폴더 (기본 QA/.wifi_survey)
#     SCAN_WAIT      scan 요청 후 결과를 읽기까지 대기 초 (기본 5 —
#                    wifi_detector.c 의 sleep(5) 와 맞춤)
#
# 결과 파일 — 장소마다 하나, 스캔된 AP 전부를 남긴다(위 5개만이 아니다).
# W 를 나중에 바꿔 보려면 아래쪽 순위도 있어야 하기 때문이다.
#     QA/.wifi_survey/<장소>.csv
#         round,rank,bssid,signal,freq,ssid
#
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
SURVEY_DIR="${SURVEY_DIR:-$PROJECT_ROOT/QA/.wifi_survey}"
SCAN_WAIT="${SCAN_WAIT:-5}"
REF_LABEL="inside"          # 등록 목록을 만들 기준 장소

# wpa_cli 호출 — WIFI_IF 가 있으면 -i 를 붙인다
wpa() {
    if [ -n "${WIFI_IF:-}" ]; then
        wpa_cli -i "$WIFI_IF" "$@"
    else
        wpa_cli "$@"
    fi
}

usage() {
    sed -n '26,32p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
}

# ---------------------------------------------------------------------------
# scan — 한 장소에서 N 회 스캔해 CSV 로 남긴다
# ---------------------------------------------------------------------------
cmd_scan() {
    local label="${1:-}" count="${2:-10}"
    [ -n "$label" ] || usage
    if ! [[ "$label" =~ ^[A-Za-z0-9_-]+$ ]]; then
        echo "장소 이름은 영문·숫자·_- 만 쓸 수 있다: $label" >&2; exit 2
    fi
    if ! [[ "$count" =~ ^[0-9]+$ ]] || [ "$count" -lt 1 ]; then
        echo "횟수는 1 이상 정수: $count" >&2; exit 2
    fi
    command -v wpa_cli >/dev/null || { echo "wpa_cli 가 없다" >&2; exit 1; }

    # 연결 확인 — 실패하면 sudo 누락이나 인터페이스 이름 문제다
    if ! wpa status >/dev/null 2>&1; then
        echo "wpa_cli status 실패. sudo 로 실행했는지, WIFI_IF 가 맞는지 확인" >&2
        exit 1
    fi

    mkdir -p "$SURVEY_DIR"
    local out="$SURVEY_DIR/$label.csv"
    if [ -f "$out" ]; then
        echo "이미 있다: $out — 이어서 기록한다 (새로 재려면 파일을 지울 것)"
    else
        echo "round,rank,bssid,signal,freq,ssid" > "$out"
    fi

    # 기존 파일에 이어 쓸 때 round 번호가 겹치지 않게 마지막 번호부터 잇는다
    local base
    base=$(awk -F, 'NR>1 && $1>m {m=$1} END {print m+0}' "$out")

    echo "[$label] ${count}회 스캔 — 회당 약 ${SCAN_WAIT}초. 자리에서 움직이지 말 것"
    local i ok=0 tries
    for ((i = 1; i <= count; i++)); do
        local round=$((base + i)) rows=""
        # 스캔이 바쁨(FAIL-BUSY)이거나 결과가 비면 두 번까지 다시 한다
        for tries in 1 2 3; do
            wpa scan >/dev/null 2>&1
            sleep "$SCAN_WAIT"
            # scan_results 형식: bssid \t freq \t signal \t flags \t ssid
            # 헤더 줄을 버리고 세기 내림차순으로 줄 세워 순위를 붙인다.
            # SSID 의 쉼표는 CSV 를 깨므로 공백으로 바꾼다
            rows=$(wpa scan_results 2>/dev/null \
                | awk -F'\t' 'NF>=3 && length($1) == 17 && $1 ~ /^[0-9a-fA-F:]+$/ {
                        ssid=$5; gsub(/,/, " ", ssid)
                        print $3 "\t" tolower($1) "\t" $2 "\t" ssid }' \
                | sort -t$'\t' -k1,1nr \
                | awk -F'\t' -v r="$round" '{
                        print r "," NR "," $2 "," $1 "," $3 "," $4 }')
            [ -n "$rows" ] && break
            echo "  $round 회: 결과 없음 — 다시 스캔 ($tries/3)"
        done
        if [ -z "$rows" ]; then
            echo "  $round 회: 실패 — 건너뜀"
            # 원인 확인용 — 첫 실패 때만 scan_results 원문 앞부분을 보여준다
            if [ -z "${raw_shown:-}" ]; then
                raw_shown=1
                echo "  ---- wpa_cli scan_results 원문(앞 5줄) ----"
                wpa scan_results 2>&1 | head -5 | cat -A | sed 's/^/  | /'
                echo "  ------------------------------------------"
            fi
            continue
        fi
        printf '%s\n' "$rows" >> "$out"
        ok=$((ok + 1))
        # 진행 상황: 위 5개 BSSID 끝 5자리만 보여준다
        local top
        top=$(printf '%s\n' "$rows" | head -5 \
            | awk -F, '{printf "%s(%s) ", substr($3,13), $4}')
        printf '  %2d 회: %d개 잡힘 | 위 5: %s\n' \
            "$round" "$(printf '%s\n' "$rows" | wc -l)" "$top"
    done

    # sudo 로 돌았으면 결과를 원래 사용자 소유로 돌린다 (report 를 sudo 없이 돌리도록)
    if [ -n "${SUDO_USER:-}" ]; then
        chown -R "$SUDO_USER": "$SURVEY_DIR" 2>/dev/null
    fi
    echo "완료: 성공 ${ok}/${count}회 → $out"
}

# ---------------------------------------------------------------------------
# report — 기록된 장소들을 계획의 판정식으로 돌려 본다
# ---------------------------------------------------------------------------
cmd_report() {
    local w="${1:-5}"
    [ -d "$SURVEY_DIR" ] || { echo "결과가 없다: $SURVEY_DIR" >&2; exit 1; }
    [ -f "$SURVEY_DIR/$REF_LABEL.csv" ] || {
        echo "기준 장소 $REF_LABEL.csv 가 없다 — 등록할 방에서 'scan $REF_LABEL' 부터" >&2
        exit 1; }
    command -v python3 >/dev/null || { echo "python3 가 없다" >&2; exit 1; }

    python3 - "$SURVEY_DIR" "$REF_LABEL" "$w" <<'PY'
import csv, glob, os, sys
from collections import Counter, defaultdict

survey_dir, ref, W = sys.argv[1], sys.argv[2], int(sys.argv[3])

# 장소 → {round: [bssid (순위순)]}
data = {}
for path in sorted(glob.glob(os.path.join(survey_dir, "*.csv"))):
    label = os.path.splitext(os.path.basename(path))[0]
    rounds = defaultdict(list)
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            rounds[int(row["round"])].append((int(row["rank"]), row["bssid"]))
    if rounds:      # 헤더만 있는 파일(스캔 전부 실패)은 빼고 본다
        data[label] = {r: [b for _, b in sorted(v)] for r, v in sorted(rounds.items())}

if ref not in data:
    print(f"{ref}.csv 에 성공한 스캔이 없다 — 다시 scan {ref}")
    sys.exit(1)

labels = [ref] + sorted(l for l in data if l != ref)

def register(w):
    """계획 3단계 흉내 — 기준 장소 스캔 중 2/3 이상에서 위 w개에 든 AP 를 채택.
    (계획은 3회 중 2회. 여기서는 회수가 많으므로 같은 비율로 쓴다)"""
    rs = data[ref]
    cnt = Counter(b for top in rs.values() for b in top[:w])
    need = -(-2 * len(rs) // 3)     # ceil(2/3 * 회수)
    return [b for b, c in cnt.most_common() if c >= need]

def overlaps(label, reg, w):
    return [len(set(top[:w]) & set(reg)) for top in data[label].values()]

def max_fail_run(passes):
    """연속 불일치 최장 길이 — 계획은 '연속 2회 불일치' 에서 닫는다"""
    run = best = 0
    for p in passes:
        run = 0 if p else run + 1
        best = max(best, run)
    return best

# ---- 1. 기준 W 로 상세 -----------------------------------------------------
reg = register(W)
N = len(reg)
K = min(N, 3)
print(f"=== W={W} 상세 ===")
print(f"등록 목록({ref} 에서 2/3 이상 위 {W}개에 든 AP): N={N}, K={K}")
for b in reg:
    print(f"    {b}")
if N == 0:
    print("등록할 AP 가 없다 — 기준 장소에서 위쪽이 매번 바뀐다. W 를 키워 볼 것")
    sys.exit(0)
if N <= 3:
    print(f"  ! N={N} ≤ 3 — 등록 AP 가 전부 잡혀야 통과한다. 한 대만 꺼져도 잠긴다")

print()
print(f"{'장소':<10} {'회수':>4} {'통과':>6}  {'연속불일치 최장':>8}  겹침 개수(회차순)")
for l in labels:
    ov = overlaps(l, reg, W)
    passes = [o >= K for o in ov]
    print(f"{l:<10} {len(ov):>4} {sum(passes):>3}/{len(ov):<3} {max_fail_run(passes):>8}"
          f"       {' '.join(map(str, ov))}")

# ---- 2. 등록 AP 가 장소마다 몇 등에 있나 — '구성 같고 순서만 다름' 판별용 ----
print()
print("등록 AP 의 장소별 평균 순위 (안 잡히면 -)")
print(f"{'bssid':<18} " + " ".join(f"{l:>8}" for l in labels))
for b in reg:
    cells = []
    for l in labels:
        ranks = [top.index(b) + 1 for top in data[l].values() if b in top]
        cells.append(f"{sum(ranks)/len(ranks):>8.1f}" if ranks else f"{'-':>8}")
    print(f"{b:<18} " + " ".join(cells))

# ---- 3. W 를 바꿔 가며 — 계획의 'W 를 5 로 할지' 근거 ---------------------
print()
print("=== W 별 요약 (통과율) ===")
others = [l for l in labels if l != ref]
print(f"{'W':>3} {'N':>3} {'K':>3} {ref:>10} " + " ".join(f"{l:>8}" for l in others))
for w in range(3, 11):
    r = register(w)
    n, k = len(r), min(len(r), 3)
    if n == 0:
        print(f"{w:>3} {0:>3} {'-':>3}  (등록 AP 없음)")
        continue
    def rate(l):
        ov = overlaps(l, r, w)
        return f"{sum(o >= k for o in ov)}/{len(ov)}"
    print(f"{w:>3} {n:>3} {k:>3} {rate(ref):>10} " + " ".join(f"{rate(l):>8}" for l in others))

# ---- 4. 결론 --------------------------------------------------------------
print()
ref_ov = overlaps(ref, reg, W)
ref_pass = sum(o >= K for o in ref_ov) / len(ref_ov)
ref_run = max_fail_run([o >= K for o in ref_ov])
worst_other = max((sum(o >= K for o in overlaps(l, reg, W)) / len(data[l])
                   for l in others), default=None)
print("=== 결론 (W=%d) ===" % W)
if worst_other is None:
    print("비교할 장소가 없다 — 복도·옆방에서도 scan 할 것")
elif ref_pass >= 0.9 and ref_run < 2 and worst_other <= 0.1:
    print("갈린다 → 계획대로 1단계 진행")
elif ref_pass >= 0.9 and worst_other > 0.1:
    print("밖에서도 통과한다 → 위 '평균 순위' 표를 볼 것.")
    print("  등록 AP 가 밖에서도 다 잡히고 순위만 밀렸다면 '구성 같고 순서만 다름' —")
    print("  순서 비교 재검토. 아예 겹치면 BT 비콘으로")
else:
    print(f"방 안에서 안정적으로 통과하지 않는다 (통과 {ref_pass:.0%}, 연속불일치 최장 {ref_run})")
    print("  → W 별 요약에서 나은 W 가 있는지 보고, 없으면 BT 비콘으로")
print("  (기준: 방 안 통과 ≥ 90% + 연속불일치 < 2, 밖 통과 ≤ 10%. 표를 직접 보고 판단할 것)")
PY
}

# ---------------------------------------------------------------------------
# fingerprint — "어떤 AP 가 보이나" 대신 "각 AP 가 얼마나 세게 보이나" 로 판정
# ---------------------------------------------------------------------------
#
#   inside 회차들의 AP별 평균 세기 = 지문
#   회차마다 지문과의 거리 = 공통 AP 들의 세기 차이 평균 (dB)
#
#       지문     9a:a8 -50   9e:4a -48   55:d3 -56   2c:f2 (없음=-90)
#       문 앞    9a:a8 -62   9e:4a -62   55:d3 -58   2c:f2 -54
#       차이          12          14           2          30(상한)  → 평균 14.5
#
#   거리가 작을수록 방 안. 3상태 판정은
#       거리 <= T_in  → 열림     T_in < 거리 < T_out → 직전 유지     거리 >= T_out → 잠김
#
#   방 안 여러 곳을 등록하면(인자로 장소 여러 개) 그중 **가장 가까운 지문**과의 거리로 판다.
#   한 곳만 등록하면 "그 자리에서 멀어질수록 잠김" 이 되어 방 단위가 안 된다.
#       bash QA/tools/wifi_survey.sh fingerprint inside deep
#
cmd_fingerprint() {
    # 인자 = 방 안으로 등록할 장소들. 없으면 inside 하나
    [ $# -gt 0 ] || set -- "$REF_LABEL"
    local l
    for l in "$@"; do
        [ -f "$SURVEY_DIR/$l.csv" ] || { echo "$l.csv 가 없다" >&2; exit 1; }
    done
    command -v python3 >/dev/null || { echo "python3 가 없다" >&2; exit 1; }

    python3 - "$SURVEY_DIR" "$@" <<'PY'
import csv, glob, os, sys
from collections import defaultdict

survey_dir, refs = sys.argv[1], sys.argv[2:]
FLOOR = -90          # 안 잡힌 AP 의 세기로 칠 값 — 판정(include/room_match.h ROOM_MISSING_DBM)과 맞춤
CAP = 30             # AP 하나의 차이 상한 — 한 AP 가 거리를 독차지하지 않게
STRONG = -75         # 지문에 없어도 이보다 세게 잡히면 "낯선 AP" 로 거리에 넣는다
SATURATED = -25      # 기준 장소 평균이 이보다 세면 포화 의심

# 장소 → [ {bssid: signal} ... ]  (회차순, 1회차 제외)
# 1회차는 직전 장소의 옛 목록이 섞여 나온다(wpa_supplicant 가 AP 를 한동안 남긴다)
data = {}
for path in sorted(glob.glob(os.path.join(survey_dir, "*.csv"))):
    label = os.path.splitext(os.path.basename(path))[0]
    rounds = defaultdict(dict)
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            rounds[int(row["round"])][row["bssid"]] = int(row["signal"])
    rs = [rounds[r] for r in sorted(rounds)][1:]
    if rs:
        data[label] = rs
for ref in refs:
    if ref not in data:
        print(f"{ref} 회차가 부족하다"); sys.exit(1)
labels = refs + sorted(l for l in data if l not in refs)

def make_fp(rounds, exclude):
    """회차 절반 이상에서 잡힌 AP 의 평균 세기(안 잡힌 회차는 FLOOR 로 계산)"""
    seen = defaultdict(list)
    for r in rounds:
        for b, s in r.items():
            seen[b].append(s)
    fp = {}
    for b, ss in seen.items():
        if len(ss) * 2 >= len(rounds) and b not in exclude:
            fp[b] = (sum(ss) + FLOOR * (len(rounds) - len(ss))) / len(rounds)
    return fp

def dist(fp, r, exclude):
    keys = set(fp) | {b for b, s in r.items() if s >= STRONG and b not in exclude}
    if not keys:
        return 0.0
    return sum(min(abs(fp.get(b, FLOOR) - r.get(b, FLOOR)), CAP) for b in keys) / len(keys)

def distances(exclude):
    """장소별 거리 목록 — 등록 지문들 중 가장 가까운 것과의 거리.
    등록 장소 자신의 회차는 자기 회차를 뺀 지문으로 잰다(leave-one-out)"""
    fps = {ref: make_fp(data[ref], exclude) for ref in refs}
    out = {}
    for l in labels:
        rs = data[l]
        row = []
        for i, r in enumerate(rs):
            cands = [fp for ref, fp in fps.items() if ref != l]
            if l in fps:
                cands.append(make_fp(rs[:i] + rs[i+1:], exclude))
            row.append(min(dist(fp, r, exclude) for fp in cands))
        out[l] = row
    return fps, out

# 포화 의심 AP — 등록 장소 어디서든 평균이 SATURATED 보다 센 것
saturated = {b for ref in refs for b, s in make_fp(data[ref], set()).items()
             if s > SATURATED}

variants = [("A. 전체 AP", set())]
if saturated:
    variants.append(("B. 포화 의심 AP 제외 (" + ", ".join(sorted(saturated)) + ")", saturated))

print(f"(각 장소 1회차 제외 — 옛 목록 섞임. 차이 상한 {CAP}dB, 안 잡힘 = {FLOOR}dBm)")
for title, ex in variants:
    fps, ds = distances(ex)
    print()
    print(f"=== {title} — 등록: {', '.join(refs)} ===")
    for ref, fp in fps.items():
        print(f"[{ref}] 지문 AP {len(fp)}개: " + ", ".join(
            f"{b[-5:]}({s:.0f})" for b, s in sorted(fp.items(), key=lambda x: -x[1])))
    print()
    print(f"{'장소':<10} {'최소':>6} {'평균':>6} {'최대':>6}   회차별 거리(dB)")
    for l in labels:
        d = ds[l]
        print(f"{l:<10} {min(d):>6.1f} {sum(d)/len(d):>6.1f} {max(d):>6.1f}   "
              + " ".join(f"{x:.0f}" for x in d))

    # 임계 T 별 "열림(거리 <= T)" 비율
    print()
    print(f"{'T':>4} " + " ".join(f"{l:>8}" for l in labels) + "   ← 거리 <= T 인 회차 수(열림)")
    for t in range(4, 23, 2):
        print(f"{t:>4} " + " ".join(f"{sum(x <= t for x in ds[l])}/{len(ds[l]):<5}".rjust(8)
                                    for l in labels))
PY
}

case "${1:-}" in
    scan)   shift; cmd_scan "$@" ;;
    report) shift; cmd_report "$@" ;;
    fingerprint) shift; cmd_fingerprint "$@" ;;
    clean)  rm -rf "$SURVEY_DIR" && echo "지움: $SURVEY_DIR" ;;
    *)      usage ;;
esac
