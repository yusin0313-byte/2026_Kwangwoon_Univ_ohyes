#!/usr/bin/env bash
# import uno 가 external_app 을 얼마나 올리는지 잰다.
#
#   bash mem/probe_uno.sh [원본.pptx]     ※ ./test.sh run 으로 스택이 떠 있어야 한다
#
# soffice.bin 79 MB 는 별도 프로세스라 이미 잡히지만, 이건 한 번도 안 잡힌 값이다 —
# import uno 가 save_and_close_libreoffice_document() 함수 안에 있어서
# (src/external_app.py:357) .pptx 를 auto_close 로 실제로 닫기 전엔 실행되지 않는다.
# 한 번 오르면 안 내려온다.
#
# 30초 안에 끝난다. external_app 재스캔이 10초 주기라(external_app.py:656) 그게 대기의 전부다.
set -u

DATA="${CAAFS_DATA_ROOT:-/tmp/fuse_root}"
PROBE="$DATA/uno_probe.pptx"

# 창이 사라질 때까지(또는 뜰 때까지) 기다린다. $1=want(1=뜨기,0=사라지기) $2=제한초
wait_win() {
    local want="$1" limit="$2" i n
    for ((i=0; i<limit*4; i++)); do
        n="$(wmctrl -l 2>/dev/null | grep -c uno_probe)"
        [ "$n" = "$want" ] && return 0
        sleep 0.25
    done
    return 1
}

# test.sh 는 bash -c "... python3 src/external_app.py" 로 띄운다(test.sh:309).
# 그래서 pgrep -f 에 셸 래퍼가 같이 걸리고, 커맨드라인이 같으니 패턴으로는 못 거른다.
# 실행 파일이 python3 인 쪽만 집는다 — 래퍼를 집으면 496 kB 가 나온다(2026-09-11 실제로 겪음).
EA=""
for pid in $(pgrep -f 'external_app.py' 2>/dev/null); do
    case "$(readlink -f "/proc/$pid/exe" 2>/dev/null)" in
        */python*) EA="$pid"; break ;;
    esac
done
[ -n "$EA" ] || { echo "external_app 이 안 떠 있다. ./test.sh run 먼저."; exit 1; }

# 이미 uno 가 올라간 프로세스면 before 가 오염된 값이라 델타가 0 으로 나온다.
# import uno 는 한 번 오르면 안 내려오므로, 재려면 external_app 을 새로 띄워야 한다.
if grep -qE 'pyuno|libuno_' "/proc/$EA/maps" 2>/dev/null; then
    echo "이 external_app 은 이미 uno 를 올린 상태다(앞서 auto_close 를 한 번 했다)."
    echo "깨끗한 값을 재려면 스택을 다시 띄울 것:  ./test.sh stop && ./test.sh run"
    exit 1
fi

SRC="${1:-$(find "$HOME" -maxdepth 3 -name '*.pptx' -not -name '.*' 2>/dev/null | head -1)}"
[ -f "$SRC" ] || { echo "쓸 .pptx 가 없다. 경로를 인자로 줄 것."; exit 1; }

BEFORE="$(awk '/^Pss:/{print $2}' "/proc/$EA/smaps_rollup")"
echo "pid=$EA  before=$BEFORE kB (아직 import uno 전)"

# 마운트를 통하면 user.cafs.policy 의 setxattr 이 무조건 -EACCES 다. 백업 경로에 직접 쓴다.
# 숨김 폴더(.으로 시작)는 external_app 재스캔이 통째로 건너뛰므로 루트 바로 아래 둔다.
cp "$SRC" "$PROBE" || exit 1
trap 'rm -f "$PROBE"' EXIT

# 조건을 전부 X 로 두면 안 된다 — "제약 없음"이라 문맥을 영영 안 벗어나 닫히는 순간이 안 온다.
# 그래서 지금 시각이 든 범위로 걸었다가, 아래에서 지나간 시간대로 바꿔 닫는다.
H="$(date +%H)"; H="${H#0}"
setfattr -n user.cafs.policy -v "1|$H|$((H+1))|X|X|X|X|X|auto_run|true" "$PROBE" || exit 1

echo -n "열리는 중"
wait_win 1 25 || { echo; echo "25초 안에 안 열렸다. 마운트에 uno_probe.pptx 가 보이는지 확인할 것."; exit 1; }
echo " → 열림"

setfattr -n user.cafs.policy -v "1|3|4|X|X|X|X|X|auto_run|true" "$PROBE"
echo -n "닫히는 중"
wait_win 0 25 || {
    echo; echo "안 닫혔다 — 저장 대화상자에 막힌 것이다. UNO 경로가 안 돌았으므로 이 값은 못 쓴다."
    exit 1
}
echo " → 닫힘"

sleep 2      # store() 후 close() 처리가 끝날 여유
AFTER="$(awk '/^Pss:/{print $2}' "/proc/$EA/smaps_rollup")"
echo "after=$AFTER kB"
echo "==> import uno 몫 = $((AFTER - BEFORE)) kB"
