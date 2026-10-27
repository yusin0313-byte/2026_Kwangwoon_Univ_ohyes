#!/usr/bin/env bash
#
# QA-LEVEL: L3
# QA-WHAT:  auto_run/auto_close 를 15가지 조건으로 실측 (USB 없이)
# QA-NEEDS: X11 + gedit·LibreOffice·Evince
# QA-RUN:   bash QA/autorun/run.sh
# QA-COVERS: H5 H6 H7 H9 H10 H11 H12 H13 H14 H15
# ===========================================================================
# run.sh — auto_run / auto_close 조합 테스트
#
# 무엇을 하나
#   문맥을 넣었다 뺐다 하면서 파일이 열리고 닫히는지를 15가지 조건으로 확인하고,
#   끝나면 리포트를 만든다.  →  QA/.last_autorun.md
#
# 하드웨어가 왜 필요 없나
#   external_app.py 는 공유 메모리를 직접 안 읽고 GET /api/context 로 읽는다.
#   그래서 감지기를 전부 빼고 fake_context.py 하나로 대체된다.
#   FUSE 데몬도 필요 없다 — external_app 은 백업 디렉터리를 직접 스캔한다.
#   필요한 것은 api_server + external_app + X11 세션 셋뿐이다.
#
# 회차마다 판정이 네 개 나온다
#   0 거짓양성  문맥이 없는 동안 열리지 않았나
#   1 auto_run   문맥 진입 후 "새로" 생긴 대상 파일 창이 있나
#   2 auto_close 이탈 시점에 "존재하던" 대상 파일 창이 닫혔나
#                — 누가 열었는지는 안 따진다. 사용자가 미리 연 창도 닫혀야 한다
#                  (2026-08-20 결정)
#   3 부수피해   진입 전부터 있던 무관한 창이 살아 있나
#
# 주의
#   * context_aggregator 가 떠 있으면 거부한다 — 둘 다 공유 메모리 writer 다
#   * X11 세션이어야 한다. Wayland 면 wmctrl 이 전부 실패한다
#   * soffice 를 강제 종료하는 회차가 있다. 시작 전에 한 번 물어본다
#   * 돌아가는 동안 다른 창을 열거나 닫지 마라
#
# 사용 예
#   bash QA/autorun/run.sh --only 1        # 1번만 (처음엔 이것부터)
#   bash QA/autorun/run.sh --only 3,10     # 타임아웃 판별용 두 회차만
#   bash QA/autorun/run.sh --ext docx
#   bash QA/autorun/run.sh --yes
# ===========================================================================

set -uo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$HERE/../.." && pwd)"

# external_app 이 스캔하는 곳. FUSE 마운트가 아니라 백업 디렉터리다.
BACKING="${CAAFS_DATA_ROOT:-/tmp/fuse_root}"

# 픽스처 폴더 이름을 점으로 시작하면 안 된다.
#
#   # external_app.py:68  refresh_registry()
#   dirs[:] = [d for d in dirs if not d.startswith('.')]
#
# external_app 은 숨김 디렉터리를 스캔에서 통째로 제외한다. 점을 붙이면 정책을
# 걸어도 auto_run 이 영원히 안 돌아, 결함이 아닌 것을 결함으로 보게 된다.
# (2026-08-20 에 실제로 겪었다)
WORKDIR="$BACKING/autorun_$$"

FIXTURES="${CAAFS_AUTORUN_FIXTURES:-$REPO_ROOT/QA/.autorun/fixtures}"
OUT_DIR="$REPO_ROOT/QA/.autorun/run"
REPORT="$REPO_ROOT/QA/.last_autorun.md"
EXT_LOG="$OUT_DIR/external_app.log"
API_LOG="$OUT_DIR/api_server.log"

# 실제로 존재할 리 없는 값이라 진짜 USB 와 섞이지 않는다.
FAKE_DEV="block:QA_AUTORUN:SN_AUTORUN:sdz9"
DEV_COND="device:$FAKE_DEV"

# ---------------------------------------------------------------------------
# 옵션
# ---------------------------------------------------------------------------
API_PORT="${PORT:-5000}"
WAIT_SEC=15          # 문맥 진입/이탈 후 관찰 대기. external_app 폴링은 10초 주기
ONLY=""
EXT_FILTER=""
ASSUME_YES=0
KEEP=0
RESET_LO=0

usage() {
    cat <<'USAGE'
사용법: bash QA/autorun/run.sh [옵션]

  --only <번호>   쉼표로 구분한 회차 번호만 돌린다 (예: --only 3,10)
  --ext <확장자>  해당 확장자 회차만 (txt|pdf|docx|pptx)
  --wait <초>     진입/이탈 후 관찰 대기 (기본 15)
  --api-port <N>  api_server 포트 (기본 5000)
  --yes           soffice 강제 종료 확인 질문을 건너뛴다
  --keep          끝나도 픽스처·문맥을 지우지 않는다
  --reset-lo      LibreOffice 프로필을 옆으로 치운다 (복구 대화상자 제거)
                  기존 프로필은 ~/.config/libreoffice.bak.<날짜> 로 남는다
  -h, --help      이 도움말

결과: QA/.last_autorun.md
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --only)     ONLY="$2"; shift 2 ;;
        --ext)      EXT_FILTER="$2"; shift 2 ;;
        --wait)     WAIT_SEC="$2"; shift 2 ;;
        --api-port) API_PORT="$2"; shift 2 ;;
        --yes|-y)   ASSUME_YES=1; shift ;;
        --keep)     KEEP=1; shift ;;
        --reset-lo) RESET_LO=1; shift ;;
        -h|--help)  usage; exit 0 ;;
        *) echo "모르는 옵션: $1"; usage; exit 2 ;;
    esac
done

API_URL="http://127.0.0.1:$API_PORT/api/context"

# ---------------------------------------------------------------------------
# 출력 도우미
# ---------------------------------------------------------------------------
C_RESET=$'\033[0m'; C_BOLD=$'\033[1m'; C_DIM=$'\033[2m'
C_GREEN=$'\033[32m'; C_RED=$'\033[31m'; C_YELLOW=$'\033[33m'; C_CYAN=$'\033[36m'

hr()    { printf '%s\n' "------------------------------------------------------------"; }
head1() { printf '\n%s%s%s\n' "$C_BOLD$C_CYAN" "$*" "$C_RESET"; hr; }
ok()    { printf '  %s[o]%s %s\n' "$C_GREEN" "$C_RESET" "$*"; }
bad()   { printf '  %s[x]%s %s\n' "$C_RED" "$C_RESET" "$*"; }
warn()  { printf '  %s[!]%s %s\n' "$C_YELLOW" "$C_RESET" "$*"; }
dim()   { printf '  %s%s%s\n' "$C_DIM" "$*" "$C_RESET"; }
die()   { bad "$*"; exit 1; }

countdown() {
    local sec="$1" msg="$2" i
    for ((i = sec; i > 0; i--)); do
        printf '\r  %s%s … %2d초%s ' "$C_DIM" "$msg" "$i" "$C_RESET"
        sleep 1
    done
    printf '\r  %s%s … 완료%s      \n' "$C_DIM" "$msg" "$C_RESET"
}

# ---------------------------------------------------------------------------
# 회차 정의
#   번호|축①|축②|축③|정책옵션|변형|설명
#     축①  clean | preopen
#     축②  -     | cold | linger | warm
#     축③  파일 이름
#     정책옵션  auto_close 옵션값 (true/false)
#     변형  -    없음
#           edit 열린 뒤 내용을 고친다 (저장 안 함)
#           re   이탈 후 다시 진입한다
# ---------------------------------------------------------------------------
ROUNDS=(
  "1|clean|-|probe_memo.txt|true|-|기본 경로 (대조군)"
  "2|clean|-|probe_doc.pdf|true|-|PDF 뷰어도 되나"
  "3|clean|cold|probe_doc.docx|true|-|LibreOffice 가 4초를 넘기나"
  "4|clean|cold|probe_slides.pptx|true|-|Impress 도 마찬가지인가"
  "5|preopen|-|probe_memo.txt|true|-|확정 결함 재현"
  "6|preopen|-|probe_doc.pdf|true|-|결함이 PDF 뷰어에도 있나"
  "7|preopen|cold|probe_doc.docx|true|-|결함이 Writer 에도 있나"
  "8|preopen|cold|probe_slides.pptx|true|-|결함이 Impress 에도 있나"
  "9|clean|linger|probe_doc.docx|true|-|프로세스만 남은 상태에서는"
  "10|clean|warm|probe_doc.docx|true|-|웜이면 되나 (3번과 비교)"
  "11|clean|-|probe_memo.txt|true|edit|저장 안 한 변경이 있으면"
  "12|clean|-|probe_memo.txt|false|-|auto_close=false 면 안 닫혀야"
  "13|clean|-|probe_memo.txt|true|re|재진입 시 다시 열리나"
  "14|clean|cold|probe_doc.docx|true|edit|Writer 를 고친 뒤에도 닫히나"
  "15|clean|cold|probe_slides.pptx|true|edit|Impress 를 고친 뒤에도 닫히나"
)

# ---------------------------------------------------------------------------
# 결과 누적
#   "번호|조합|거짓양성|auto_run|auto_close|부수피해|비고"
# ---------------------------------------------------------------------------
RESULTS=()
ENV_NOTES=()      # 환경 메모 (linger 성립 여부, xdotool 유무 등)
DETAILS=()        # 실패 상세 (회차별 로그·창목록)

HAS_XDOTOOL=0

# ---------------------------------------------------------------------------
# 리포트 — trap 보다 먼저 정의한다
#
# manual_qa.sh 가 같은 실수를 했었다: 리포트 생성이 스크립트 맨 끝에만 있어서
# Ctrl-C 로 나가면 판정이 통째로 사라졌다.
# ---------------------------------------------------------------------------
REPORT_WRITTEN=0
write_report() {
    [ "$REPORT_WRITTEN" -eq 1 ] && return 0

    # 회차를 하나도 안 돌았으면 리포트를 쓰지 않는다.
    # 시작 확인에서 취소하거나 사전 점검에서 멈춘 경우인데, 여기서 빈 리포트를
    # 쓰면 직전 실행 결과가 .md.1 로 밀려나 두 번 취소하면 아예 사라진다.
    if [ "${#RESULTS[@]}" -eq 0 ]; then
        REPORT_WRITTEN=1
        return 0
    fi

    REPORT_WRITTEN=1

    # 직전 리포트는 밀어둔다 — 두 번 돌려 비교할 수 있어야 한다
    [ -f "$REPORT" ] && mv -f "$REPORT" "$REPORT.1" 2>/dev/null

    local n_pass=0 n_fail=0 n_skip=0 n_na=0
    local row v
    for row in ${RESULTS[@]+"${RESULTS[@]}"}; do
        IFS='|' read -r _n _c v0 v1 v2 v3 _note <<< "$row"
        for v in "$v0" "$v1" "$v2" "$v3"; do
            case "$v" in
                PASS) n_pass=$((n_pass+1)) ;;
                FAIL) n_fail=$((n_fail+1)) ;;
                SKIP) n_skip=$((n_skip+1)) ;;
                N/A)  n_na=$((n_na+1)) ;;
            esac
        done
    done

    {
        echo "# auto_run / auto_close 실측 리포트"
        echo ""
        echo "- 일시: $(date '+%Y-%m-%d %H:%M:%S')"
        echo "- 실행: \`bash QA/autorun/run.sh\`"
        echo "- 세션: ${XDG_SESSION_TYPE:-unknown}"
        echo "- 대기: 진입/이탈 후 각 ${WAIT_SEC}초 (external_app 폴링은 10초 주기)"
        echo "- 문맥: 가짜 장치 \`$DEV_COND\` (하드웨어 없이 \`fake_context.py\` 주입)"
        echo ""
        echo "## 집계"
        echo ""
        echo "| PASS | FAIL | SKIP | N/A |"
        echo "|---|---|---|---|"
        echo "| $n_pass | **$n_fail** | $n_skip | $n_na |"
        echo ""
        echo "> **FAIL 0 이면 통과다.**"
        echo "> SKIP 은 판정할 수 없었던 칸(앞 단계가 실패해 잴 대상이 없음),"
        echo "> N/A 는 물을 필요가 없는 칸(preopen 회차의 auto_run 등)이다."
        echo ""
        echo "## 결과"
        echo ""
        echo "| # | 조합 | 거짓양성 | auto_run | auto_close | 부수피해 | 비고 |"
        echo "|---|---|---|---|---|---|---|"
        for row in ${RESULTS[@]+"${RESULTS[@]}"}; do
            IFS='|' read -r n c v0 v1 v2 v3 note <<< "$row"
            echo "| $n | \`$c\` | $v0 | $v1 | **$v2** | $v3 | $note |"
        done
        echo ""

        # 스크립트가 뽑는 결론 — 사람이 표를 비교하지 않아도 되게
        echo "## 결론"
        echo ""
        local n_concl=0
        local r3 r10
        r3="$(verdict_of 3 auto_run)"
        r10="$(verdict_of 10 auto_run)"
        [ -n "$r3$r10" ] && n_concl=$((n_concl+1))
        if [ "$r3" = "FAIL" ] && [ "$r10" = "PASS" ]; then
            echo "- **원인은 4초 타임아웃으로 확정된다.** 3번(cold) 실패, 10번(warm) 통과."
            echo "  \`external_app.py\` 의 \`find_opened_window(..., timeout=4)\` 를 늘리면 고쳐진다."
        elif [ "$r3" = "FAIL" ] && [ "$r10" = "FAIL" ]; then
            echo "- **타임아웃이 아니다.** 3번·10번 둘 다 실패했다 — 창을 지목하는 로직 자체의"
            echo "  문제다. 대기 시간을 늘려도 안 고쳐진다."
        elif [ "$r3" = "PASS" ] && [ "$r10" = "PASS" ]; then
            echo "- 3번(cold)·10번(warm) 모두 통과 — LibreOffice 경로는 정상이다."
        elif [ "$r3" = "PASS" ] && [ "$r10" = "FAIL" ]; then
            # 웜이 콜드보다 나쁠 이유가 없다. 이건 환경 오염 신호다.
            echo "- **이 결과는 앞뒤가 안 맞는다.** 콜드(3번)가 통과했는데 웜(10번)이 실패했다."
            echo "  웜이 콜드보다 느릴 이유가 없으므로 **환경이 오염된 것**으로 봐야 한다"
            echo "  (LibreOffice 복구 대화상자, 시작 센터, 앞 회차의 잔여 창 등)."
            echo "  환경 메모를 확인하고 **다시 돌려라.** 이 값으로 판단하면 안 된다."
        elif [ -n "$r3$r10" ]; then
            echo "- 3번=$r3, 10번=$r10 — 한쪽이 판정되지 않아 **비교로 결론을 낼 수 없다.**"
        fi
        local r5
        r5="$(verdict_of 5 auto_close)"
        if [ "$r5" = "FAIL" ]; then
            n_concl=$((n_concl+1))
            echo "- 5번 \`auto_close FAIL\` 은 **이미 확인된 결함**이다(같은 파일 선점). 새 문제가 아니다."
        elif [ "$r5" = "PASS" ]; then
            n_concl=$((n_concl+1))
            echo "- 5번이 통과했다. **확정 결함이 고쳐졌다는 뜻이다** — 트러블슈팅 문서를 갱신해라."
        fi

        local r11
        r11="$(verdict_of 11 auto_close)"
        if [ "$r11" = "FAIL" ]; then
            n_concl=$((n_concl+1))
            echo "- 11번 실패 = **저장 안 한 변경이 있으면 창이 안 닫힌다**(gedit). D-Bus 저장"
            echo "  (\`close_gedit_tab()\`)이 실패했다 — external-app 로그의 \`[auto_close] gedit\` 줄과"
            echo "  \`xprop\`·\`gdbus\`·\`xdg-mime\` 설치 여부, 기본 앱이 gedit 인지 확인."
        elif [ "$r11" = "PASS" ]; then
            n_concl=$((n_concl+1))
            echo "- 11번 통과 = 저장 안 한 변경이 있어도 gedit 가 D-Bus 로 저장한 뒤 닫힌다."
        fi

        # 14·15 는 UNO 의 저장 후 닫기 — 이 기능을 넣은 이유 자체다.
        local r14 r15
        r14="$(verdict_of 14 auto_close)"
        r15="$(verdict_of 15 auto_close)"
        if [ "$r14" = "PASS" ] && [ "$r15" = "PASS" ]; then
            n_concl=$((n_concl+1))
            echo "- 14·15 통과 = **고친 \`.docx\`/\`.pptx\` 도 저장 후 조용히 닫힌다.**"
            echo "  UNO 경로가 의도대로 동작한다는 뜻이다."
        elif [ "$r14" = "FAIL" ] || [ "$r15" = "FAIL" ]; then
            n_concl=$((n_concl+1))
            echo "- 14 또는 15 실패 = **UNO 의 저장 후 닫기가 안 먹었다.** 리스너가 없었는지"
            echo "  (\`[auto_save]\` 줄 유무), \`read_only\` 가 걸려 \`store()\` 가 막혔는지 확인해라."
        fi

        # 창 지목이 어떻게 실패하는가 — 비고에 남은 문구를 모아 유형별로 센다.
        # 이게 "4초 타임아웃이냐 아니냐" 보다 실제로 더 중요한 정보다.
        local n_wrongwin n_fallback
        n_wrongwin="$(printf '%s\n' ${RESULTS[@]+"${RESULTS[@]}"} | grep -c '대상이 아닌 창' || true)"
        n_fallback="$(printf '%s\n' ${RESULTS[@]+"${RESULTS[@]}"} | grep -c 'pkill 폴백' || true)"

        if [ "${n_wrongwin:-0}" -gt 0 ]; then
            n_concl=$((n_concl+1))
            echo "- **${n_wrongwin}개 회차에서 문서 창이 아닌 창을 닫았다.**"
            echo "  \`0x…0003\` 처럼 앱이 맨 처음 만드는 창(스플래시·시작 화면)을 문서 창으로"
            echo "  착각한 것이다. 4초 시점엔 문서 창이 아직 없고 그것만 있어서"
            echo "  \`find_opened_window()\` 가 후보 1개짜리로 잡는다."
            echo "  **대기 시간을 늘려도 안 고쳐진다** — 잘못된 후보를 잡는 문제다."
        fi
        if [ "${n_fallback:-0}" -gt 0 ]; then
            n_concl=$((n_concl+1))
            echo "- **${n_fallback}개 회차가 \`pkill -f <경로>\` 폴백으로 내려갔다.**"
            echo "  이 폴백은 앱이 콜드로 떠서 cmdline 에 경로가 남았을 때만 우연히 먹힌다."
            echo "  서비스형(gedit)이나 웜 상태에서는 아무것도 못 죽인다."
        fi

        # 결론을 낼 근거가 없으면 그렇다고 적는다. 빈 절을 남기면 "문제가 없다"로
        # 읽히기 쉬운데, 실제로는 "판단할 회차를 안 돌렸다" 이다.
        if [ "$n_concl" -eq 0 ]; then
            echo "- **이번 실행만으로는 결론을 낼 수 없다.** 판단에 쓰는 회차를 안 돌렸다."
            echo "  - 3번(cold) vs 10번(warm) → 4초 타임아웃이 원인인지"
            echo "  - 5번(선점) → 확정 결함이 아직 있는지"
            echo "  - 11번(저장 안 함) → 다른 회차의 PASS 가 조건부인지"
        fi
        echo ""

        if [ "${#ENV_NOTES[@]}" -gt 0 ]; then
            echo "## 환경 메모"
            echo ""
            local note
            for note in "${ENV_NOTES[@]}"; do echo "- $note"; done
            echo ""
        fi

        if [ "${#DETAILS[@]}" -gt 0 ]; then
            echo "## 상세"
            local d
            for d in "${DETAILS[@]}"; do printf '%b\n' "$d"; done
            echo ""
        fi

        echo "## 원본"
        echo ""
        echo "- external_app 로그: \`QA/.autorun/run/external_app.log\`"
        echo "- api_server 로그: \`QA/.autorun/run/api_server.log\`"
        echo "- 창 스냅샷: \`QA/.autorun/run/r*_[0123]_*.txt\` (\`wmctrl -lpx\` 형식)"
        # 첫 실행이면 직전 리포트가 없다. 없는 파일을 안내하지 않는다.
        [ -f "$REPORT.1" ] && echo "- 직전 리포트: \`QA/.last_autorun.md.1\`"
    } > "$REPORT"
}

# 회차 번호와 항목으로 판정값 하나를 꺼낸다 (결론 문장을 만들 때 쓴다)
verdict_of() {
    local want_n="$1" what="$2" row
    for row in ${RESULTS[@]+"${RESULTS[@]}"}; do
        IFS='|' read -r n _c v0 v1 v2 v3 _note <<< "$row"
        [ "$n" != "$want_n" ] && continue
        case "$what" in
            false_pos)  printf '%s' "$v0" ;;
            auto_run)   printf '%s' "$v1" ;;
            auto_close) printf '%s' "$v2" ;;
            collateral) printf '%s' "$v3" ;;
        esac
        return 0
    done
    printf ''
}

# ---------------------------------------------------------------------------
# 정리 — 어떤 경로로 끝나든 여기를 지난다
# ---------------------------------------------------------------------------
API_PID=""
EXT_PID=""
CLEANED=0

cleanup() {
    [ "$CLEANED" -eq 1 ] && return 0
    CLEANED=1

    head1 "정리"

    # 우리가 띄운 것만 내린다. 남의 프로세스는 건드리지 않는다.
    if [ -n "$EXT_PID" ] && kill -0 "$EXT_PID" 2>/dev/null; then
        kill "$EXT_PID" 2>/dev/null; wait "$EXT_PID" 2>/dev/null
        ok "external_app.py 종료"
    fi
    if [ -n "$API_PID" ] && kill -0 "$API_PID" 2>/dev/null; then
        kill "$API_PID" 2>/dev/null; wait "$API_PID" 2>/dev/null
        ok "api_server.py 종료"
    fi

    if [ "$KEEP" -eq 1 ]; then
        warn "--keep — 픽스처와 문맥을 남긴다"
        dim "직접 지우려면: rm -rf '$WORKDIR' && python3 QA/tools/fake_context.py --clear"
    else
        python3 "$REPO_ROOT/QA/tools/fake_context.py" --clear >/dev/null 2>&1 && \
            ok "문맥 비움"
        [ -d "$WORKDIR" ] && rm -rf "$WORKDIR" && ok "작업 폴더 삭제: $WORKDIR"
    fi

    write_report
    if [ "${#RESULTS[@]}" -eq 0 ]; then
        dim "돌린 회차가 없어 리포트는 만들지 않았다 (직전 리포트를 보존한다)"
    else
        ok "리포트: QA/.last_autorun.md"
    fi
}

# INT/TERM 은 핸들러 안에서 **반드시 직접 나간다.**
#
# `trap cleanup INT` 만 걸면 bash 는 핸들러를 돌린 뒤 중단된 자리에서 실행을
# 계속한다. 회차 중간에 Ctrl-C 를 누르면 프로세스를 다 내리고 문맥을 지운
# 상태로 남은 회차를 계속 도는 꼴이 된다. 그래서 exit 를 붙인다.
trap 'echo ""; warn "중단 요청 (Ctrl-C)"; cleanup; exit 130' INT
trap 'echo ""; warn "종료 신호"; cleanup; exit 143' TERM
trap cleanup EXIT

# ---------------------------------------------------------------------------
# 창 관찰
# ---------------------------------------------------------------------------
# wmctrl -lpx 형식: <id> <desktop> <pid> <class> <host> <title...>
snap_windows() { wmctrl -lpx 2>/dev/null; }

describe_window() {
    local wid="$1" snap="$2"
    grep -m1 "^$wid " "$snap" 2>/dev/null | awk '{
        id=$1; cls=$4; $1=$2=$3=$4=$5=""; sub(/^ +/,"");
        printf "%s [%s] %s", id, cls, $0
    }'
}

# 이 창의 제목이 대상 파일을 가리키는가.
# 확장자를 뗀 이름도 본다 — LibreOffice 는 "probe_doc.docx - LibreOffice Writer",
# 앱에 따라 확장자를 빼고 보여주는 경우도 있다.
is_target_window() {
    local title_lc="${1,,}"
    local base="$2"
    local stem="${base%.*}"
    [[ "$title_lc" == *"${base,,}"* ]] && return 0
    [ -n "$stem" ] && [[ "$title_lc" == *"${stem,,}"* ]] && return 0
    return 1
}

# 두 스냅샷을 비교해 "새로 생긴 창" 중 대상 파일 창만 골라낸다.
# 나머지(무관한 창)는 noise 로 따로 모은다 — 판정에서 빼되 리포트에는 남긴다.
NEW_TARGET_IDS=""
NEW_NOISE_IDS=""
REUSED_IDS=""
diff_new_windows() {
    local before="$1" after="$2" base="$3"
    NEW_TARGET_IDS=""
    NEW_NOISE_IDS=""
    REUSED_IDS=""
    local wid title btitle
    while read -r wid; do
        [ -z "$wid" ] && continue
        title="$(grep -m1 "^$wid " "$after" | cut -d' ' -f6-)"

        if grep -q "^$wid " "$before"; then
            # 이미 있던 창 — 제목이 대상 파일로 **바뀌었으면** 창 재사용이다.
            #
            # 웜 상태의 LibreOffice 는 비어 있는 "Untitled 1" 창에 문서를 얹고
            # 제목만 바꾼다. 새 창이 안 생기므로 "새 창만 보는" 방식으로는
            # 열린 것을 놓친다. 그러면 실제로는 열렸는데 auto_run 실패로 센다.
            btitle="$(grep -m1 "^$wid " "$before" | cut -d' ' -f6-)"
            if is_target_window "$title" "$base" && ! is_target_window "$btitle" "$base"; then
                REUSED_IDS="$REUSED_IDS$wid"$'\n'
            fi
            continue
        fi

        if is_target_window "$title" "$base"; then
            NEW_TARGET_IDS="$NEW_TARGET_IDS$wid"$'\n'
        else
            NEW_NOISE_IDS="$NEW_NOISE_IDS$wid"$'\n'
        fi
    done < <(awk '{print $1}' "$after")
}

# 스냅샷 안에서 대상 파일 창을 전부 찾는다 (누가 열었는지 안 따진다)
find_target_windows() {
    local snap="$1" base="$2" wid title
    while read -r wid; do
        [ -z "$wid" ] && continue
        title="$(grep -m1 "^$wid " "$snap" | cut -d' ' -f6-)"
        is_target_window "$title" "$base" && printf '%s\n' "$wid"
    done < <(awk '{print $1}' "$snap")
}

# ---------------------------------------------------------------------------
# soffice 상태 제어
# ---------------------------------------------------------------------------
# soffice 를 내린다. **순하게 먼저, SIGKILL 은 최후에.**
#
# 문서가 열린 채로 SIGKILL 을 맞으면 LibreOffice 는 그걸 크래시로 기록하고,
# 그 뒤로 켤 때마다 "Document Recovery" 대화상자를 띄운다. 그러면 정작 대상
# 문서는 안 열리고, 테스트는 그걸 "auto_run 실패"로 세게 된다 —
# 결함이 아닌 것을 결함으로 읽는다. (2026-08-22 첫 전량 실행에서 실제로 겪음)
#
# 그래서 창 닫기 → SIGTERM → (정말 안 되면) SIGKILL 순서로 간다.
kill_soffice() {
    pgrep -f 'soffice\.bin' >/dev/null 2>&1 || return 0

    # 1) 창을 정상적으로 닫는다. 우리가 여는 문서는 수정한 적이 없으므로
    #    저장 여부를 묻지 않고 닫힌다.
    local id
    for id in $(wmctrl -lx 2>/dev/null | grep -i 'soffice\|libreoffice' | awk '{print $1}'); do
        wmctrl -ic "$id" 2>/dev/null
    done
    sleep 4
    pgrep -f 'soffice\.bin' >/dev/null 2>&1 || return 0

    # 2) SIGTERM. LibreOffice 는 이걸 받으면 정상 종료 절차를 밟는다.
    pkill -TERM -f 'soffice\.bin' 2>/dev/null
    sleep 5
    pgrep -f 'soffice\.bin' >/dev/null 2>&1 || return 0

    # 3) 최후 수단. 여기까지 오면 복구 상태가 생긴다 — 그 사실을 남긴다.
    warn "soffice 가 정상 종료를 거부한다 — SIGKILL 로 내린다"
    warn "이 때문에 다음 실행에서 복구 대화상자가 뜰 수 있다"
    ENV_NOTES+=("soffice 를 SIGKILL 로 내렸다 — LibreOffice 복구 상태가 생겼을 수 있다")
    pkill -9 -f 'soffice\.bin' 2>/dev/null
    sleep 2
    ! pgrep -f 'soffice\.bin' >/dev/null 2>&1
}

# LibreOffice 가 크래시 복구 상태인가.
# 복구 대기 문서가 있으면 backup 폴더에 파일이 남는다.
lo_recovery_pending() {
    local d
    for d in "$HOME"/.config/libreoffice/*/user/backup; do
        [ -d "$d" ] || continue
        [ -n "$(ls -A "$d" 2>/dev/null)" ] && return 0
    done
    return 1
}

# 복구 상태를 없앤다. 프로필을 통째로 옆으로 치우면 LibreOffice 가 새로 만든다.
# 되돌리려면 옮긴 폴더를 제자리에 놓으면 된다.
reset_lo_profile() {
    kill_soffice
    local src="$HOME/.config/libreoffice"
    [ -d "$src" ] || { ok "LibreOffice 프로필이 없다 — 할 일 없음"; return 0; }
    local dst="$src.bak.$(date +%Y%m%d_%H%M%S)"
    mv "$src" "$dst" || { bad "프로필을 옮기지 못했다"; return 1; }
    ok "프로필을 치웠다: $dst"
    dim "되돌리려면: rm -rf '$src' && mv '$dst' '$src'"
    return 0
}

# 이 창이 LibreOffice 가 문서 대신 띄운 창인가.
#
# 두 가지를 구분해야 한다.
#   차단성 — 복구 대화상자, 시작 센터. 문서가 **대신** 안 열린다
#   성가심 — Tip of the Day. 문서와 **함께** 뜬다. 문서가 열렸으면 무해하다
#
# 처음엔 둘을 같이 묶었다가 문서가 멀쩡히 열린 회차를 무효로 버렸다.
# 그래서 차단성만 여기서 본다.
is_lo_blocker_window() {
    local t="${1,,}"
    case "$t" in
        *"document recovery"*|*"문서 복구"*) return 0 ;;
    esac
    # 시작 센터 — 제목이 "LibreOffice 7.3" 처럼 버전만 있는 창
    [[ "$t" =~ ^libreoffice[[:space:]]*[0-9.]*$ ]] && return 0
    return 1
}

# 판정에서 빼도 되는 LibreOffice 부속 창인가 (부수 피해 집계에서도 제외).
# 우리가 만든 잡음이지 사용자의 창이 아니다.
is_lo_noise_window() {
    local t="${1,,}"
    is_lo_blocker_window "$t" && return 0
    case "$t" in
        *"tip of the day"*|*"오늘의 팁"*) return 0 ;;
    esac
    return 1
}

# 프로필에 "귀찮은 것 끄기" 설정을 넣는다.
#
# 프로필을 새로 만들면 Tip of the Day 와 첫 실행 마법사가 매번 뜬다. 그 창이
# wmctrl -ic 를 막아 soffice 가 안 죽고, 결국 SIGKILL 로 가서 **복구 상태가
# 다시 생긴다.** 원점으로 돌아가는 고리라 끊어야 한다.
#
# registrymodifications.xcu 에 직접 써넣는다 — soffice 를 띄워 설정을 만질
# 필요가 없고 결과가 결정적이다.
lo_harden_profile() {
    local dir="$HOME/.config/libreoffice/4/user"
    local xcu="$dir/registrymodifications.xcu"
    mkdir -p "$dir" || return 1

    local items='<item oor:path="/org.openoffice.Office.Common/Misc"><prop oor:name="ShowTipOfTheDay" oor:op="fuse"><value>false</value></prop></item>
<item oor:path="/org.openoffice.Office.Common/Misc"><prop oor:name="FirstRun" oor:op="fuse"><value>false</value></prop></item>
<item oor:path="/org.openoffice.Office.Recovery/RecoveryInfo"><prop oor:name="Enabled" oor:op="fuse"><value>false</value></prop></item>'

    if [ ! -f "$xcu" ]; then
        {
            echo '<?xml version="1.0" encoding="UTF-8"?>'
            echo '<oor:items xmlns:oor="http://openoffice.org/2001/registry" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">'
            printf '%s\n' "$items"
            echo '</oor:items>'
        } > "$xcu" || return 1
    elif ! grep -q 'ShowTipOfTheDay' "$xcu"; then
        # </oor:items> 바로 앞에 끼워 넣는다
        local tmp="$xcu.tmp$$"
        awk -v ins="$items" '
            /<\/oor:items>/ && !done { print ins; done = 1 }
            { print }
        ' "$xcu" > "$tmp" && mv -f "$tmp" "$xcu" || { rm -f "$tmp"; return 1; }
    fi

    ok "LibreOffice 첫 실행 대화상자·자동복구를 껐다"
    dim "  Tip of the Day / 첫 실행 마법사 / AutoRecovery"
    return 0
}

# 창이 실제로 뜰 때까지 기다린다.
# 고정 sleep 을 쓰면 느린 VM 에서 아직 안 뜬 채로 회차가 시작된다.
wait_soffice_window() {
    local i
    for ((i = 0; i < 40; i++)); do
        sleep 1
        wmctrl -lx 2>/dev/null | grep -qi 'soffice\|libreoffice' && { sleep 2; return 0; }
    done
    return 1
}

warm_soffice() {
    kill_soffice
    setsid soffice --writer >/dev/null 2>&1 &
    wait_soffice_window
}

# 창은 다 닫고 프로세스만 남긴다.
#   0 프로세스 남음 (의도한 상태) / 1 프로세스도 같이 죽음 / 2 만들기 실패
linger_soffice() {
    warm_soffice || return 2
    local id
    for id in $(wmctrl -lx 2>/dev/null | grep -i 'soffice\|libreoffice' | awk '{print $1}'); do
        wmctrl -ic "$id" 2>/dev/null
    done
    sleep 5
    wmctrl -lx 2>/dev/null | grep -qi 'soffice\|libreoffice' && return 2
    pgrep -f 'soffice\.bin' >/dev/null 2>&1 && return 0
    return 1
}

# ---------------------------------------------------------------------------
# 돌릴 회차 고르기
# ---------------------------------------------------------------------------
SELECTED=()
for r in "${ROUNDS[@]}"; do
    IFS='|' read -r n ax1 ax2 file opt variant desc <<< "$r"

    if [ -n "$ONLY" ]; then
        found=0
        for want in $(printf '%s' "$ONLY" | tr ',' ' '); do
            [ "$want" = "$n" ] && found=1
        done
        [ "$found" -eq 0 ] && continue
    fi

    if [ -n "$EXT_FILTER" ]; then
        [[ "$file" == *".$EXT_FILTER" ]] || continue
    fi

    SELECTED+=("$r")
done

[ "${#SELECTED[@]}" -eq 0 ] && die "돌릴 회차가 없다 (--only / --ext 조건 확인)"

# edit 회차(11번)는 맨 뒤로 보낸다.
#
# 저장 안 한 변경이 있는 창은 닫으려 하면 "저장하시겠습니까" 대화상자가 뜨고
# 창이 안 닫힌다 — 그게 그 회차가 보려는 것이다. 문제는 그 창이 다음 회차의
# 기준선에 남는다는 것. 같은 파일 이름이라 대상 창으로 잡혀 판정을 오염시킨다.
# 순서를 바꿔 뒤 회차가 없게 만든다.
_normal=(); _edit=()
for r in "${SELECTED[@]}"; do
    IFS='|' read -r _n _a1 _a2 _f _o variant _d <<< "$r"
    if [ "$variant" = "edit" ]; then _edit+=("$r"); else _normal+=("$r"); fi
done
SELECTED=(${_normal[@]+"${_normal[@]}"} ${_edit[@]+"${_edit[@]}"})

# ---------------------------------------------------------------------------
# 사전 점검
# ---------------------------------------------------------------------------
head1 "사전 점검"

# X11 인가. 다 돌리고 나서 알면 늦다.
if [ "${XDG_SESSION_TYPE:-}" = "wayland" ]; then
    die "Wayland 세션이다. wmctrl 이 동작하지 않는다 — 'Ubuntu on Xorg' 로 다시 로그인해라"
fi
ok "세션: ${XDG_SESSION_TYPE:-unknown}"

for cmd in wmctrl setfattr getfattr python3 xdg-open curl; do
    command -v "$cmd" >/dev/null 2>&1 || die "$cmd 가 없다"
done
ok "필수 명령 확인"

# edit 회차(11·14·15)는 창에 글자를 넣어야 한다.
# 그 회차를 안 돌리는 실행에서는 이 얘기를 꺼내지 않는다 — 돌리지도 않은 회차가
# 환경 메모에 뜨면 리포트를 읽는 사람이 헷갈린다.
round_selected() {
    local want="$1" r
    for r in "${SELECTED[@]}"; do
        [ "${r%%|*}" = "$want" ] && return 0
    done
    return 1
}

# edit 회차가 하나라도 선택됐나. 번호를 박아 두면 회차를 늘릴 때마다 낡는다.
edit_rounds_selected() {
    local r _n _a1 _a2 _f _o variant _d
    for r in "${SELECTED[@]}"; do
        IFS='|' read -r _n _a1 _a2 _f _o variant _d <<< "$r"
        [ "$variant" = "edit" ] && return 0
    done
    return 1
}

if command -v xdotool >/dev/null 2>&1; then
    HAS_XDOTOOL=1
    edit_rounds_selected && ok "xdotool 있음 — 저장 안 한 변경(11·14·15) 실행 가능"
elif edit_rounds_selected; then
    warn "xdotool 이 없다 — 11·14·15 는 SKIP 한다 (sudo apt install xdotool)"
    ENV_NOTES+=("\`xdotool\` 이 없어 저장 안 한 변경 회차(11·14·15)를 건너뛰었다")
fi

# aggregator 와 fake_context 는 둘 다 공유 메모리 writer 다.
pgrep -x context_aggregator >/dev/null 2>&1 && \
    die "context_aggregator 가 떠 있다. 먼저 종료해라 (공유 메모리 writer 충돌)"
ok "context_aggregator 없음"

# LibreOffice 크래시 복구 상태 — 이게 남아 있으면 LO 회차가 통째로 무효가 된다.
# 문서 대신 "Document Recovery" 대화상자가 떠서 창이 안 생기고, 테스트는 그걸
# auto_run 실패로 센다. 다 돌리고 나서 알면 15분을 버린다.
need_lo=0
for r in "${SELECTED[@]}"; do
    IFS='|' read -r _n _a1 _a2 f _o _v _d <<< "$r"
    case "$f" in *.docx|*.pptx|*.odt|*.odp) need_lo=1 ;; esac
done

if [ "$RESET_LO" -eq 1 ]; then
    warn "LibreOffice 프로필을 옆으로 치운다 (설정이 초기화된다)"
    if [ "$ASSUME_YES" -eq 0 ]; then
        printf '  계속할까? [y/N] '
        read -r ans
        case "$ans" in y|Y|yes|YES) ;; *) die "중단." ;; esac
    fi
    reset_lo_profile || die "프로필 초기화 실패"
    lo_harden_profile || warn "프로필 설정을 못 넣었다 — 첫 실행 대화상자가 뜰 수 있다"
elif [ "$need_lo" -eq 1 ] && lo_recovery_pending; then
    bad "LibreOffice 가 크래시 복구 상태다"
    bad "이대로 돌리면 문서 대신 'Document Recovery' 창이 떠서 docx/pptx 회차가 전부 무효가 된다"
    echo ""
    dim "푸는 방법 둘 중 하나:"
    dim "  1) LibreOffice 를 직접 켜서 복구 창의 'Discard' 를 누른다"
    dim "  2) bash QA/autorun/run.sh --reset-lo   (프로필을 옆으로 치운다. 설정 초기화)"
    echo ""
    die "중단"
fi
[ "$need_lo" -eq 1 ] && ok "LibreOffice 복구 상태 없음"

pgrep -f 'external_app\.py' >/dev/null 2>&1 && \
    die "external_app.py 가 이미 떠 있다. 먼저 종료해라 (두 개가 같은 파일을 연다)"
ok "external_app.py 중복 없음"

mkdir -p "$BACKING" 2>/dev/null
[ -w "$BACKING" ] || die "백업 디렉터리에 쓸 수 없다: $BACKING"
ok "백업 디렉터리: $BACKING"

# xattr 이 되는 파일시스템인가
_probe="$BACKING/.xattr_probe_$$"
: > "$_probe"
setfattr -n user.cafs.probe -v ok "$_probe" 2>/dev/null || {
    rm -f "$_probe"; die "$BACKING 에서 user xattr 을 쓸 수 없다 (tmpfs 옵션 확인)"
}
rm -f "$_probe"
ok "xattr 사용 가능"

# 시험 문서 — 없으면 만들어 준다
need_files=()
for r in "${SELECTED[@]}"; do
    IFS='|' read -r _n _a1 _a2 file _o _v _d <<< "$r"
    [ -s "$FIXTURES/$file" ] || need_files+=("$file")
done
if [ "${#need_files[@]}" -gt 0 ]; then
    warn "시험 문서가 없다: ${need_files[*]}"
    dim "만드는 중 — QA/autorun/fixtures.sh"
    bash "$HERE/fixtures.sh" || die "시험 문서 생성 실패"
    for r in "${SELECTED[@]}"; do
        IFS='|' read -r _n _a1 _a2 file _o _v _d <<< "$r"
        [ -s "$FIXTURES/$file" ] || die "여전히 없다: $FIXTURES/$file"
    done
fi
ok "시험 문서 준비됨"

mkdir -p "$OUT_DIR" || die "출력 폴더를 만들 수 없다: $OUT_DIR"
: > "$EXT_LOG"; : > "$API_LOG"

# ---------------------------------------------------------------------------
# 시작 확인 — soffice 강제 종료가 포함되면 묻는다
# ---------------------------------------------------------------------------
need_kill=0
for r in "${SELECTED[@]}"; do
    IFS='|' read -r _n _a1 ax2 _f _o _v _d <<< "$r"
    [ "$ax2" != "-" ] && need_kill=1
done

echo ""
printf '%s돌릴 회차 %d개%s\n' "$C_BOLD" "${#SELECTED[@]}" "$C_RESET"
for r in "${SELECTED[@]}"; do
    IFS='|' read -r n ax1 ax2 file opt variant desc <<< "$r"
    printf '  %2s  %-8s %-7s %-18s %s\n' "$n" "$ax1" "$ax2" "$file" "$desc"
done
# 회차마다 붙는 시간이 다르다 — 대충이 아니라 조건별로 더한다.
est_total=0
for r in "${SELECTED[@]}"; do
    IFS='|' read -r _n ax1 ax2 _f _o variant _d <<< "$r"
    est=$((12 + WAIT_SEC * 2 + 10))          # 기본: 무문맥 관찰 + 진입/이탈 대기 + 잡비용
    [ "$ax1" = "preopen" ] && est=$((est + 14))
    case "$ax2" in cold) est=$((est + 6));; warm) est=$((est + 20));; linger) est=$((est + 28));; esac
    [ "$variant" = "re" ]   && est=$((est + WAIT_SEC * 2))
    [ "$variant" = "edit" ] && est=$((est + 6))
    est_total=$((est_total + est))
done
printf '  예상 소요: 약 %d분 %d초 (%d회)\n' "$((est_total / 60))" "$((est_total % 60))" "${#SELECTED[@]}"

if [ "$need_kill" -eq 1 ] && [ "$ASSUME_YES" -eq 0 ]; then
    echo ""
    warn "회차 사이에 LibreOffice(soffice)를 강제 종료한다."
    warn "저장하지 않은 문서가 열려 있으면 지금 저장해라."
    warn "돌아가는 동안 다른 창을 열거나 닫지 마라 — 판정이 오염된다."
    echo ""
    printf '  계속할까? [y/N] '
    read -r answer
    case "$answer" in y|Y|yes|YES) ;; *) echo "  중단."; exit 0 ;; esac
fi

# ---------------------------------------------------------------------------
# 기동
# ---------------------------------------------------------------------------
head1 "기동"

mkdir -p "$WORKDIR" || die "작업 폴더를 만들 수 없다: $WORKDIR"
ok "작업 폴더: $WORKDIR"

# api_server — external_app 이 여기서 문맥을 읽는다
if curl -fsS "$API_URL" >/dev/null 2>&1; then
    ok "api_server 이미 떠 있음 (포트 $API_PORT) — 새로 띄우지 않는다"
else
    ( cd "$REPO_ROOT" || exit 1
      PORT="$API_PORT" CAAFS_FILE_ROOT="$BACKING" exec python3 -u src/backend/api_server.py
    ) >>"$API_LOG" 2>&1 &
    API_PID=$!
    for ((i = 0; i < 20; i++)); do
        sleep 1
        curl -fsS "$API_URL" >/dev/null 2>&1 && break
    done
    curl -fsS "$API_URL" >/dev/null 2>&1 || {
        bad "api_server 가 안 뜬다 — $API_LOG 확인"; die "중단"
    }
    ok "api_server 기동 (pid $API_PID, 포트 $API_PORT)"
fi

# external_app — 반드시 src/ 안에서 띄운다.
# ../include/caafs_socket.h 를 상대경로로 읽기 때문이다.
# -u 를 빼면 로그가 버퍼에 갇혀 실시간 판정이 안 된다.
( cd "$REPO_ROOT/src" || exit 1
  CAAFS_DATA_ROOT="$BACKING" CAAFS_CONTEXT_API="$API_URL" exec python3 -u external_app.py
) >>"$EXT_LOG" 2>&1 &
EXT_PID=$!
sleep 3
kill -0 "$EXT_PID" 2>/dev/null || { bad "external_app 이 죽었다 — $EXT_LOG 확인"; die "중단"; }
ok "external_app.py 기동 (pid $EXT_PID)"

# ---------------------------------------------------------------------------
# 한 회차
# ---------------------------------------------------------------------------
run_round() {
    local n="$1" ax1="$2" ax2="$3" file="$4" opt="$5" variant="$6" desc="$7"

    local combo="$ax1/$ax2/${file##*.}"
    [ "$variant" = "edit" ] && combo="$combo(수정)"
    [ "$variant" = "re" ]   && combo="$combo(재진입)"
    [ "$opt" = "false" ]    && combo="$combo(close=false)"

    head1 "회차 $n — $combo   $desc"

    local v_false="SKIP" v_run="SKIP" v_close="SKIP" v_coll="SKIP" note=""
    local f_base="$OUT_DIR/r${n}_0_base.txt"
    local f_idle="$OUT_DIR/r${n}_1_idle.txt"
    local f_open="$OUT_DIR/r${n}_2_open.txt"
    local f_close="$OUT_DIR/r${n}_3_close.txt"
    local log_start; log_start=$(( $(wc -l < "$EXT_LOG") + 1 ))

    # --- 11번은 xdotool 이 없으면 통째로 건너뛴다 ------------------------
    if [ "$variant" = "edit" ] && [ "$HAS_XDOTOOL" -eq 0 ]; then
        warn "xdotool 이 없어 건너뛴다"
        RESULTS+=("$n|$combo|SKIP|SKIP|SKIP|SKIP|xdotool 없음")
        return 0
    fi

    # --- 파일 배치 + 정책 부착 --------------------------------------------
    local target="$WORKDIR/$file"
    cp -f "$FIXTURES/$file" "$target" || { bad "복사 실패"; return 1; }

    # rule_id|start|end|wifi|bt|process|network|device|action|option
    local policy="r_auto$n|X|X|X|X|X|X|$DEV_COND|auto_run|$opt"
    setfattr -n user.cafs.policy -v "$policy" "$target" || { bad "정책 부착 실패"; return 1; }
    dim "정책: $policy"

    # --- 축 ② : soffice 상태 만들기 ---------------------------------------
    case "$ax2" in
        cold)
            kill_soffice && ok "soffice 종료 — 콜드 상태" || {
                warn "soffice 가 안 죽는다"
                ENV_NOTES+=("회차 $n — soffice 종료 실패. 콜드 상태가 아닐 수 있다")
            }
            ;;
        linger)
            linger_soffice
            case $? in
                0) ok "프로세스만 남음 — 잔류 상태" ;;
                1) warn "창을 닫자 프로세스도 죽었다 — 이 시스템엔 잔류 상태가 없다"
                   ENV_NOTES+=("회차 $n — 창을 닫으면 soffice 도 종료된다. **사실상 cold 와 동일**") ;;
                *) warn "잔류 상태를 못 만들었다"
                   ENV_NOTES+=("회차 $n — 잔류 상태 생성 실패. 결과를 신뢰하지 말 것") ;;
            esac
            ;;
        warm)
            warm_soffice && ok "soffice 창 확인 — 웜 상태" || {
                warn "soffice 창이 40초 안에 안 떴다"
                ENV_NOTES+=("회차 $n — 웜 상태 생성 실패. 결과를 신뢰하지 말 것")
            }
            ;;
    esac

    # --- 기준선 -----------------------------------------------------------
    snap_windows > "$f_base"

    # --- 축 ① : preopen 이면 미리 연다 ------------------------------------
    local preopened=""
    if [ "$ax1" = "preopen" ]; then
        dim "대상 파일을 미리 연다"
        setsid xdg-open "$target" >/dev/null 2>&1 &
        sleep 12
        snap_windows > "$f_base"          # 미리 연 창까지 포함해 기준선을 다시 잡는다
        preopened="$(find_target_windows "$f_base" "$file")"
        if [ -n "$preopened" ]; then
            ok "미리 연 창 $(printf '%s' "$preopened" | grep -c .) 개"
        else
            warn "미리 열기에 실패했다 — 창을 못 찾았다"
            ENV_NOTES+=("회차 $n — 미리 열기 실패. auto_close 판정을 신뢰하지 말 것")
        fi
    fi

    # --- 판정 0: 문맥이 없는 동안 열리지 않는가 ---------------------------
    # external_app 폴링 한 주기(10초)를 그냥 기다린다. 어차피 필요한 대기다.
    countdown 12 "문맥 없이 관찰 (열리면 안 된다)"
    snap_windows > "$f_idle"
    diff_new_windows "$f_base" "$f_idle" "$file"
    if [ -z "$NEW_TARGET_IDS" ]; then
        v_false="PASS"; ok "거짓 양성 없음"
    else
        v_false="FAIL"
        bad "문맥이 없는데 열렸다"
        note="문맥 없이 열림"
    fi

    # --- 문맥 진입 --------------------------------------------------------
    say_enter() { printf '  %s문맥 진입%s — 가짜 USB 를 꽂는다\n' "$C_BOLD" "$C_RESET"; }
    say_enter
    python3 "$REPO_ROOT/QA/tools/fake_context.py" --device "$FAKE_DEV" \
        >>"$OUT_DIR/fake_context.log" 2>&1 || warn "문맥 주입 실패"
    countdown "$WAIT_SEC" "auto_run 을 기다린다"
    snap_windows > "$f_open"

    # --- 판정 1: auto_run --------------------------------------------------
    diff_new_windows "$f_idle" "$f_open" "$file"
    local opened_ids="$NEW_TARGET_IDS"
    local noise_ids="$NEW_NOISE_IDS"
    local reused_ids="$REUSED_IDS"

    # 창 재사용도 "열린 것"으로 센다. 사용자 눈에는 파일이 열린 것과 같다.
    if [ -n "$reused_ids" ]; then
        local rwid
        while read -r rwid; do
            [ -z "$rwid" ] && continue
            opened_ids="$opened_ids$rwid"$'\n'
        done <<< "$reused_ids"
        dim "기존 창을 재사용해 열렸다 (새 창이 안 생겼다)"
        note="${note:+$note / }기존 빈 창을 재사용해 열렸다"
    fi

    local n_opened; n_opened="$(printf '%s' "$opened_ids" | grep -c . || true)"

    if [ "$ax1" = "preopen" ] && [ "$n_opened" -eq 0 ]; then
        # 단일 인스턴스 앱이면 새 창이 안 생기는 게 정상이다.
        # 이미 열려 있었으니 "열렸나"를 물을 이유가 없다.
        v_run="N/A"
        dim "새 창 없음 — 이미 열려 있었으므로 판정 대상 아님"
    elif [ "$n_opened" -gt 0 ]; then
        v_run="PASS"
        local wid
        while read -r wid; do
            [ -z "$wid" ] && continue
            ok "열림: $(describe_window "$wid" "$f_open")"
        done <<< "$opened_ids"
    else
        v_run="FAIL"
        bad "창이 안 떴다"
        # 원인을 로그로 가른다
        if ! tail -n "+$log_start" "$EXT_LOG" | grep -q '\[auto_run\]'; then
            note="정책 미인식 — [auto_run] 로그가 없다"
        else
            note="앱이 안 떴다 — 연결 프로그램 또는 4초 타임아웃"
        fi
        bad "$note"
    fi

    local blocker=0
    if [ -n "$noise_ids" ]; then
        warn "그 사이 뜬 무관한 창 $(printf '%s' "$noise_ids" | grep -c .) 개 (판정 제외)"
        local wid ntitle
        while read -r wid; do
            [ -z "$wid" ] && continue
            dim "$(describe_window "$wid" "$f_open")"
            ntitle="$(grep -m1 "^$wid " "$f_open" | cut -d' ' -f6-)"
            is_lo_blocker_window "$ntitle" && blocker=1
        done <<< "$noise_ids"
    fi

    # LibreOffice 복구/시작 화면이 **문서 대신** 떴으면 이 회차는 무효다.
    #
    # 단, 대상 문서 창이 열렸다면 그 창들은 그냥 옆에 뜬 것이므로 무효가 아니다.
    # 처음엔 이 조건 없이 버렸다가 문서가 멀쩡히 열린 회차를 날렸다.
    if [ "$blocker" -eq 1 ] && [ "$n_opened" -eq 0 ] && [ "$ax1" != "preopen" ]; then
        bad "LibreOffice 복구/시작 화면이 문서 대신 떴다 — 이 회차는 무효다"
        warn "복구 상태를 지우고 다시 돌려라: bash QA/autorun/run.sh --reset-lo"
        ENV_NOTES+=("회차 $n — **LibreOffice 복구/시작 화면 때문에 무효.** 재실행 필요")
        RESULTS+=("$n|$combo|SKIP|SKIP|SKIP|SKIP|LibreOffice 복구 화면 — 무효")

        # 문맥을 반드시 비우고 나간다.
        # 안 그러면 USB 가 꽂힌 채로 다음 회차가 시작되어 거짓 양성이 뜨고,
        # 이 회차의 auto_close 가 다음 회차 도중에 터진다. (실제로 겪었다)
        python3 "$REPO_ROOT/QA/tools/fake_context.py" --clear \
            >>"$OUT_DIR/fake_context.log" 2>&1
        sleep "$WAIT_SEC"
        kill_soffice >/dev/null 2>&1
        rm -f "$target"
        sleep 2
        return 0
    fi
    [ "$blocker" -eq 1 ] && \
        dim "복구/시작 화면이 옆에 떴지만 문서는 열렸다 — 판정은 유효하다"

    # --- 13번: 재진입이면 여기서 한 번 나갔다 다시 들어온다 ---------------
    if [ "$variant" = "re" ]; then
        dim "재진입 시험 — 한 번 나갔다 다시 들어온다"
        python3 "$REPO_ROOT/QA/tools/fake_context.py" --clear >>"$OUT_DIR/fake_context.log" 2>&1
        countdown "$WAIT_SEC" "1차 이탈"
        local f_mid="$OUT_DIR/r${n}_2b_mid.txt"
        snap_windows > "$f_mid"

        python3 "$REPO_ROOT/QA/tools/fake_context.py" --device "$FAKE_DEV" \
            >>"$OUT_DIR/fake_context.log" 2>&1
        countdown "$WAIT_SEC" "2차 진입 — 다시 열리나"
        snap_windows > "$f_open"

        diff_new_windows "$f_mid" "$f_open" "$file"
        if [ -n "$NEW_TARGET_IDS" ]; then
            ok "재진입 시 다시 열렸다"
            opened_ids="$NEW_TARGET_IDS"
            v_run="PASS"
        else
            # 1차 이탈에서 안 닫혔으면 여전히 열려 있는 것이라 구분이 필요하다
            if [ -n "$(find_target_windows "$f_mid" "$file")" ]; then
                note="1차 이탈에서 안 닫혀 재진입을 판정할 수 없다"
                warn "$note"
            else
                v_run="FAIL"
                note="재진입 시 다시 열리지 않았다 (triggered 리셋 안 됨)"
                bad "$note"
            fi
        fi
    fi

    # --- 문맥 이탈 --------------------------------------------------------
    # auto_close 판정 대상 = 지금 존재하는 대상 파일 창 전부.
    # 누가 열었는지 안 따진다 — 사용자가 미리 연 창도 닫혀야 한다(2026-08-20 결정).
    local before_close; before_close="$(find_target_windows "$f_open" "$file")"

    # --- edit 회차(11·14·15): 창 내용을 고친다 (저장하지 않는다) -----------
    if [ "$variant" = "edit" ] && [ -n "$before_close" ]; then
        local edit_wid; edit_wid="$(printf '%s' "$before_close" | head -1)"
        dim "창에 글자를 넣는다 (저장하지 않음)"
        wmctrl -ia "$edit_wid" 2>/dev/null
        sleep 2

        # Impress 는 슬라이드 뷰에서 그냥 타이핑하면 어디에도 안 들어간다.
        # Tab 으로 첫 개체를 고르고 F2 로 텍스트 편집에 들어가야 한다.
        # (gedit·Writer 는 커서가 이미 본문에 있어 그럴 필요가 없다)
        if [ "${file##*.}" = "pptx" ]; then
            xdotool key --clearmodifiers Escape 2>/dev/null
            xdotool key --clearmodifiers Tab 2>/dev/null
            sleep 1
            xdotool key --clearmodifiers F2 2>/dev/null
            sleep 1
        fi

        xdotool type --delay 40 "DIRTY" 2>/dev/null
        sleep 2

        # 편집 모드에서 빠져나온다 — 수정된 상태 자체는 그대로 남는다.
        [ "${file##*.}" = "pptx" ] && xdotool key --clearmodifiers Escape 2>/dev/null
        ok "수정됨 — 이제 닫으려 하면 저장 여부를 물을 것이다"
    fi

    printf '  %s문맥 이탈%s — USB 를 뺀다\n' "$C_BOLD" "$C_RESET"
    python3 "$REPO_ROOT/QA/tools/fake_context.py" --clear \
        >>"$OUT_DIR/fake_context.log" 2>&1 || warn "문맥 비우기 실패"
    countdown "$WAIT_SEC" "auto_close 를 기다린다"
    snap_windows > "$f_close"

    # --- 판정 2: auto_close ------------------------------------------------
    local n_left=0 n_closed=0
    if [ -z "$before_close" ]; then
        v_close="SKIP"
        [ -z "$note" ] && note="열린 창이 없어 판정 불가"
        dim "닫을 대상이 없다 — SKIP"
    else
        local wid
        while read -r wid; do
            [ -z "$wid" ] && continue
            # 창이 남아 있어도 제목에서 대상 파일이 빠졌으면 "닫힘"이다 — gedit 는
            # 그 파일 탭만 닫으므로 다른 탭(사용자 문서)이 있으면 창 ID 가 그대로 남는다.
            if grep -q "^$wid " "$f_close" && \
               is_target_window "$(grep -m1 "^$wid " "$f_close" | cut -d' ' -f6-)" "$file"; then
                n_left=$((n_left + 1))
            else
                n_closed=$((n_closed + 1))
            fi
        done <<< "$before_close"

        if [ "$opt" = "false" ]; then
            # 12번 — 안 닫히는 것이 기대 동작이다. 판정을 뒤집는다.
            if [ "$n_closed" -eq 0 ]; then
                v_close="PASS"; ok "안 닫힘 — 기대대로 (auto_close=false)"
            else
                v_close="FAIL"; bad "auto_close=false 인데 $n_closed 개가 닫혔다"
                note="close=false 인데 닫혔다"
            fi
        else
            if [ "$n_left" -eq 0 ]; then
                v_close="PASS"; ok "$n_closed 개 전부 닫힘"
            else
                v_close="FAIL"
                bad "$n_left 개가 안 닫혔다"
                if [ "$variant" = "edit" ]; then
                    note="저장 대화상자가 떠서 창이 남았다"
                elif tail -n "+$log_start" "$EXT_LOG" | grep -q 'process fallback'; then
                    note="창 추적 실패로 pkill 폴백을 탔다"
                else
                    note="wmctrl -ic 로 안 닫혔다"
                fi
                bad "$note"
            fi
        fi
    fi

    # --- external_app 이 "엉뚱한 창"을 닫지 않았나 -------------------------
    #
    # 로그의 `closed via window 0xNNN` 가 실제 대상 창 목록에 없으면, 자기가 연
    # 문서가 아니라 다른 창(시작 센터 등)을 닫은 것이다. 창은 하나 사라졌으니
    # 겉보기엔 동작한 것 같지만 정작 문서는 그대로 남는다 — 원인 진단이
    # 완전히 달라지므로 따로 잡아낸다.
    local closed_ids
    closed_ids="$(tail -n "+$log_start" "$EXT_LOG" \
        | sed -n 's/.*closed via window \(0x[0-9a-fA-F]*\).*/\1/p')"
    if [ -n "$closed_ids" ] && [ -n "$before_close" ]; then
        local cid norm_before norm_cid
        while read -r cid; do
            [ -z "$cid" ] && continue
            # 창 ID 표기가 다를 수 있다 (0x03200003 vs 0x3200003)
            norm_cid="$(printf '%d' "$cid" 2>/dev/null || echo -1)"
            local matched=0 bid
            while read -r bid; do
                [ -z "$bid" ] && continue
                norm_before="$(printf '%d' "$bid" 2>/dev/null || echo -2)"
                [ "$norm_cid" = "$norm_before" ] && matched=1
            done <<< "$before_close"
            if [ "$matched" -eq 0 ]; then
                bad "엉뚱한 창을 닫았다: $cid 는 대상 문서 창이 아니다"
                note="${note:+$note / }대상이 아닌 창($cid)을 닫았다"
            fi
        done <<< "$closed_ids"
    fi

    # --- 판정 3: 부수 피해 -------------------------------------------------
    # 기준선에 있던 창 중 사라진 것. 단, 미리 연 창은 닫히는 게 정상이므로 뺀다.
    # 재사용된 창도 뺀다 — 웜 LO 가 빈 `Untitled 1` 창에 문서를 열면 기준선의
    # 그 창 ID 가 곧 우리 문서 창이 되므로, 닫혀도 사용자 창이 죽은 것이 아니다.
    local n_coll=0 n_lo_noise=0 wid btitle
    while read -r wid; do
        [ -z "$wid" ] && continue
        grep -q "^$wid " "$f_close" && continue
        [ -n "$preopened" ] && grep -qx -- "$wid" <<< "$preopened" && continue
        [ -n "$reused_ids" ] && grep -qx -- "$wid" <<< "$reused_ids" && continue

        # LibreOffice 시작 센터·복구 대화상자·팁 창은 우리가 만든 잡음이지
        # 사용자의 창이 아니다. 이것들이 죽은 걸 "부수 피해"로 세면 실제
        # 부수 피해(사용자 문서가 죽는 것)와 구별이 안 된다.
        btitle="$(grep -m1 "^$wid " "$f_base" | cut -d' ' -f6-)"
        if is_lo_noise_window "$btitle"; then
            n_lo_noise=$((n_lo_noise + 1))
            continue
        fi

        n_coll=$((n_coll + 1))
        bad "무관한 창이 죽었다: $(describe_window "$wid" "$f_base")"
    done < <(awk '{print $1}' "$f_base")

    [ "$n_lo_noise" -gt 0 ] && \
        dim "LibreOffice 부속 창 ${n_lo_noise}개도 같이 닫혔다 (잡음 — 피해 집계 제외)"

    if [ "$n_coll" -eq 0 ]; then
        v_coll="PASS"; ok "부수 피해 없음"
    else
        v_coll="FAIL"
        note="${note:+$note / }무관한 창 ${n_coll}개가 죽었다"
    fi

    # --- edit + LibreOffice: 정말 "수정된 상태" 로 닫혔나 -------------------
    #
    # 타이핑이 창에 안 들어갔으면 문서는 깨끗한 채로 닫힌다. 그건 이 회차가
    # 보려던 것이 아닌데 화면에는 PASS 로 보인다. `external_app` 이 남기는
    # `[auto_save]` 줄로 실제 저장 여부를 확인해 그 PASS 를 걸러낸다.
    if [ "$variant" = "edit" ] && [[ "$file" == *.docx || "$file" == *.pptx ]]; then
        if tail -n "+$log_start" "$EXT_LOG" | grep -q '\[auto_save\] saved:'; then
            ok "UNO 가 저장 후 닫았다 — 이 회차가 보려던 경로다"
        elif tail -n "+$log_start" "$EXT_LOG" | grep -q '\[auto_save\] no changes:'; then
            warn "문서가 수정되지 않았다 — 타이핑이 안 들어갔다. 이 회차의 판정은 무효다"
            v_close="SKIP"
            note="${note:+$note / }수정 주입 실패(no changes) — 판정 무효"
            ENV_NOTES+=("회차 $n — 타이핑이 창에 안 들어가 \`no changes\` 로 닫혔다. 판정 무효")
        else
            warn "[auto_save] 줄이 없다 — UNO 경로를 안 탔다 (리스너가 없었나)"
            note="${note:+$note / }UNO 경로 미진입"
        fi
    fi

    # --- 근거 로그 ---------------------------------------------------------
    local logs
    logs="$(tail -n "+$log_start" "$EXT_LOG" | grep -E '\[auto_run|\[auto_close|\[auto_save' || true)"
    if [ -n "$logs" ]; then
        echo ""
        dim "external_app 로그"
        while IFS= read -r line; do dim "  $line"; done <<< "$logs"
    else
        warn "[auto_run]/[auto_close] 줄이 없다 — 정책을 못 읽었거나 문맥이 안 맞았다"
    fi

    RESULTS+=("$n|$combo|$v_false|$v_run|$v_close|$v_coll|$note")

    # 실패한 회차만 상세를 남긴다 — 리포트가 로그로 뒤덮이지 않게
    if [ "$v_false" = "FAIL" ] || [ "$v_run" = "FAIL" ] || \
       [ "$v_close" = "FAIL" ] || [ "$v_coll" = "FAIL" ]; then
        local d="\n### 회차 $n — \`$combo\`\n\n"
        d="$d- 원인: ${note:-(미분류)}\n"
        d="$d- 정책: \`$policy\`\n\n"
        d="$d\`\`\`\n${logs:-(로그 없음)}\n\`\`\`\n"
        DETAILS+=("$d")
    fi

    # 회차 정리 — 다음 회차 기준선을 오염시키지 않게 우리가 연 창을 닫는다
    #
    # edit 회차는 문서가 수정된 상태라 그냥 닫으면 저장 대화상자가 뜨고 안 닫힌다.
    # Ctrl+Z 로 방금 넣은 글자를 되돌려 "수정 안 됨" 상태로 만든 뒤에 닫는다.
    # (저장은 하지 않는다 — 원본을 건드리면 안 된다)
    while read -r wid; do
        [ -z "$wid" ] && continue
        grep -q "^$wid " "$f_close" || continue
        # 재사용된 창(사용자가 미리 열어 둔 gedit 창 등)은 대상 파일이 이미 빠졌으면
        # 건드리지 않는다 — 창을 닫으면 사용자의 다른 탭까지 닫힌다.
        # 아직 대상 파일이 보이면 예전처럼 정리한다.
        if printf '%s' "$reused_ids" | grep -qx "$wid" && \
           ! is_target_window "$(grep -m1 "^$wid " "$f_close" | cut -d' ' -f6-)" "$file"; then
            continue
        fi
        if [ "$variant" = "edit" ] && [ "$HAS_XDOTOOL" -eq 1 ]; then
            wmctrl -ia "$wid" 2>/dev/null
            sleep 1
            xdotool key --clearmodifiers ctrl+z 2>/dev/null
            xdotool key --clearmodifiers ctrl+z 2>/dev/null
            sleep 1
        fi
        wmctrl -ic "$wid" 2>/dev/null
    done <<< "$before_close"
    sleep 2

    # 그래도 남아 있으면 대화상자가 화면에 떠 있다는 뜻이다. 조용히 넘기면
    # 사람이 나중에 "왜 창이 떠 있지" 하게 된다.
    if [ "$variant" = "edit" ]; then
        # find_target_windows 는 스냅샷 파일을 두 번 읽는다(목록 + 제목 조회).
        # 프로세스 치환 <(...) 은 한 번만 읽히므로 실제 파일로 넘긴다.
        local f_after="$OUT_DIR/r${n}_4_after.txt"
        snap_windows > "$f_after"
        local still; still="$(find_target_windows "$f_after" "$file")"
        if [ -n "$still" ]; then
            warn "저장 대화상자가 화면에 남아 있을 수 있다 — 직접 닫아라 (저장하지 말 것)"
            ENV_NOTES+=("회차 $n — 수정된 창이 안 닫혔다. 화면에 대화상자가 남았을 수 있다")
        fi
    fi
    [ "$ax2" != "-" ] && kill_soffice >/dev/null 2>&1
    rm -f "$target"
    sleep 2
    return 0
}

# ---------------------------------------------------------------------------
# 실행
# ---------------------------------------------------------------------------
for r in "${SELECTED[@]}"; do
    IFS='|' read -r n ax1 ax2 file opt variant desc <<< "$r"
    run_round "$n" "$ax1" "$ax2" "$file" "$opt" "$variant" "$desc"
done

# ---------------------------------------------------------------------------
# 종합
# ---------------------------------------------------------------------------
head1 "종합"

printf '  %-3s %-26s %-9s %-9s %-11s %s\n' "#" "조합" "거짓양성" "auto_run" "auto_close" "부수피해"
printf '  %s\n' "--------------------------------------------------------------------------"
n_fail=0
for row in ${RESULTS[@]+"${RESULTS[@]}"}; do
    IFS='|' read -r n c v0 v1 v2 v3 note <<< "$row"
    printf '  %-3s %-26s %-9s %-9s %-11s %s\n' "$n" "$c" "$v0" "$v1" "$v2" "$v3"
    [ -n "$note" ] && printf '      %s%s%s\n' "$C_DIM" "$note" "$C_RESET"
    for v in "$v0" "$v1" "$v2" "$v3"; do
        [ "$v" = "FAIL" ] && n_fail=$((n_fail + 1))
    done
done
echo ""

if [ "$n_fail" -eq 0 ]; then
    ok "FAIL 0 — 전 회차 통과"
else
    bad "FAIL ${n_fail}칸 — 리포트의 '상세' 절에서 근거 로그를 확인해라"
fi

# cleanup() 이 write_report 를 부른다
exit 0
