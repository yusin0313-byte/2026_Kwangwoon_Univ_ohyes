#!/usr/bin/env bash
# Nautilus 에 얹힌 파이썬 몫의 하한을 뽑는다. 즉시 끝난다.
#
#   bash mem/probe_nautilus.sh      ※ Nautilus 창이 하나 열려 있어야 한다
#
# 확장을 뺐다 넣고 재는 방식은 못 쓴다 — Nautilus PSS 가 썸네일 캐시·열린 창 수·
# 다른 확장에 따라 수십 MB 씩 흔들려서 우리 델타 6~10 MB 가 그 노이즈에 묻힌다.
# 매핑에서 libpython/gi 몫만 직접 뽑으면 설치·제거 없이 한 번에 나온다.
set -u

N="$(pgrep -x nautilus | head -1)"
[ -n "$N" ] || { echo "Nautilus 가 안 떠 있다. 창을 하나 열고 다시. (확장은 상주 비용이 아니다)"; exit 1; }
echo "pid=$N"

# 매핑이 아예 없으면 확장이 로드되지 않은 것이다(배치 위치나 python3-nautilus 문제).
grep -qE 'libpython|_gi|nautilus-python' "/proc/$N/smaps" \
    || { echo "libpython/gi 매핑이 없다 — 확장이 로드되지 않았다."; exit 1; }

pmap -x "$N" | awk '/libpython|_gi\.|pyuno/ {rss+=$3; print "  " $0}
                    END {printf "==> RSS 합 = %d kB (하한)\n", rss}'

# 다른 nautilus-python 확장이 이미 있으면 인터프리터를 공유하므로 위 값은 우리 델타가
# 아니다. 그때 우리 몫은 모듈 수십 kB 뿐이다.
echo "설치된 확장 (우리 것 말고 더 있으면 위 값은 우리 델타가 아니다):"
ls -1 "$HOME/.local/share/nautilus-python/extensions/" \
      /usr/share/nautilus-python/extensions/ 2>/dev/null | grep -v '^$' | sed 's/^/  /'
