#!/usr/bin/env bash
# ===========================================================================
# fixtures.sh — auto_run 테스트용 시험 문서 만들기
#
# 무엇을 하나
#   run.sh 가 열어볼 **진짜** 문서를 만든다.
#
#   빈 파일 이름만 .pdf / .docx 로 바꾸면 뷰어가 아예 안 열린다. 그러면 창이
#   안 뜨는데 테스트는 그걸 "auto_run 실패"로 센다 — 결함이 아닌 것을 결함으로
#   읽게 된다. 그래서 내용이 든 진짜 파일이 필요하다.
#
#   만드는 것
#     probe_memo.txt      gedit 등
#     probe_doc.docx      LibreOffice Writer
#     probe_slides.pptx   LibreOffice Impress
#     probe_doc.pdf       Evince 등
#
#   --media 를 주면 확장자 적용 범위 확인용도 만든다
#     probe_image.png / probe_archive.zip / probe_video.* / probe_noext
#
#   이름과 내용은 전부 ASCII 다. 대상 우분투에 한글 입력기가 없어 명령줄에
#   그대로 칠 수 있어야 하고, 한글 폰트가 없으면 문서가 네모로 보여 판정이
#   헷갈리기 때문이다.
#
# 어떻게 만드나
#   LibreOffice 를 headless 로 돌려 변환한다. 변환 원본은 flat ODF
#   (.fodt / .fodp) — XML 파일 하나짜리 ODF 다.
#     * zip 을 조립할 필요가 없다 (일반 .odt/.odp 는 zip 컨테이너다)
#     * 인코딩이 XML 선언에 박혀 있어 문자셋 추측이 끼어들지 않는다
#     * .pptx 는 헤드리스로 만들 원본이 마땅치 않아 특히 이 방식이 필요하다
#
# 사용자가 열어둔 LibreOffice 는 건드리지 않는다
#   -env:UserInstallation= 으로 임시 프로필을 준다. 이걸 안 하면 --convert-to 가
#   실행 중인 인스턴스와 충돌해 조용히 빈 파일을 뱉는다.
#
# 사용 예
#   bash QA/autorun/fixtures.sh
#   bash QA/autorun/fixtures.sh --only docx,pptx
#   bash QA/autorun/fixtures.sh --media      # png,zip,mp4,noext 도
#   bash QA/autorun/fixtures.sh --force
# ===========================================================================

set -uo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$HERE/../.." && pwd)"

# run.sh 와 같은 곳을 본다. 바꾸려면 양쪽을 같이 바꿔야 한다.
OUT_DIR="${CAAFS_AUTORUN_FIXTURES:-$REPO_ROOT/QA/.autorun/fixtures}"

ONLY=""
WANT_MEDIA=0
FORCE=0

# 기본으로 만드는 것 — auto_run/auto_close 회차가 쓰는 문서들
DEFAULT_KINDS="txt docx pptx pdf"

# 추가로 만들 수 있는 것 — "어떤 확장자까지 auto_run 이 되는가" 를 볼 때 쓴다.
# 예전 `tests/manual/check_auto_run_scope.sh` 가 보던 범위를 여기로 흡수했다
# (2026-08-23). 그 스크립트는 창이 떴는지 대략적인 신호만 봤고,
# `QA/autorun/run.sh` 가 판정까지 대신하므로 폐기했다.
EXTRA_KINDS="png zip mp4 noext"

ALL_KINDS="$DEFAULT_KINDS $EXTRA_KINDS"

usage() {
    cat <<'USAGE'
사용법: bash QA/autorun/fixtures.sh [옵션]

  --only <목록>   쉼표로 구분. 기본은 txt,docx,pptx,pdf
  --media         png,zip,mp4,noext 도 만든다 (확장자 적용 범위 확인용)
  --force         이미 있는 파일도 다시 만든다
  --out <경로>    출력 위치 (기본 QA/.autorun/fixtures)
  -h, --help      이 도움말

만든 파일은 run.sh 가 자동으로 찾아 쓴다.
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --only)  ONLY="$2"; shift 2 ;;
        --media) WANT_MEDIA=1; shift ;;
        --force) FORCE=1; shift ;;
        --out)   OUT_DIR="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "모르는 옵션: $1"; usage; exit 2 ;;
    esac
done

# ---------------------------------------------------------------------------
# 출력 도우미 — run.sh 와 같은 모양으로 맞춘다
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

# ---------------------------------------------------------------------------
# 만들 목록
# ---------------------------------------------------------------------------
KINDS="$DEFAULT_KINDS"
[ "$WANT_MEDIA" -eq 1 ] && KINDS="$KINDS $EXTRA_KINDS"
if [ -n "$ONLY" ]; then
    KINDS="$(printf '%s' "$ONLY" | tr ',' ' ')"
    for k in $KINDS; do
        case " $ALL_KINDS " in
            *" $k "*) ;;
            *) die "모르는 확장자: $k (가능: $ALL_KINDS)" ;;
        esac
    done
fi

want() { case " $KINDS " in *" $1 "*) return 0 ;; *) return 1 ;; esac; }

NEED_SOFFICE=0
for k in docx pptx pdf; do want "$k" && NEED_SOFFICE=1; done

# ---------------------------------------------------------------------------
# 사전 점검
# ---------------------------------------------------------------------------
head1 "사전 점검"

SOFFICE=""
if [ "$NEED_SOFFICE" -eq 1 ]; then
    for cand in soffice libreoffice; do
        command -v "$cand" >/dev/null 2>&1 && { SOFFICE="$cand"; break; }
    done
    [ -z "$SOFFICE" ] && die "soffice(libreoffice) 가 없다. sudo apt install libreoffice"
    ok "LibreOffice: $(command -v "$SOFFICE")"

    # 떠 있어도 막지 않는다 — 임시 프로필을 쓰므로 충돌하지 않는다.
    pgrep -f 'soffice\.bin' >/dev/null 2>&1 && \
        dim "LibreOffice 가 이미 떠 있다 — 임시 프로필을 쓰므로 그 창은 안 건드린다"
else
    ok "soffice 불필요 (txt 만 만든다)"
fi

mkdir -p "$OUT_DIR" || die "출력 폴더를 만들 수 없다: $OUT_DIR"
ok "출력 위치: $OUT_DIR"

# 변환 작업장 — 원본 flat ODF 와 임시 LibreOffice 프로필이 여기 들어간다.
WORK="$(mktemp -d)" || die "임시 폴더 생성 실패"
LO_PROFILE="$WORK/loprofile"
CONV_LOG="$WORK/convert.log"
# INT/TERM 은 핸들러 안에서 직접 나간다. trap 만 걸어두면 bash 는 핸들러를 돌린
# 뒤 중단된 자리에서 실행을 계속해, 작업 폴더가 지워진 채로 변환을 이어간다.
trap 'rm -rf "$WORK"' EXIT
trap 'echo ""; warn "중단 요청 (Ctrl-C)"; rm -rf "$WORK"; exit 130' INT
trap 'rm -rf "$WORK"; exit 143' TERM

# ---------------------------------------------------------------------------
# 변환 원본 — flat ODF (XML 한 장)
# ---------------------------------------------------------------------------
DOC_SRC="$WORK/probe_doc.fodt"
PPT_SRC="$WORK/probe_slides.fodp"

cat > "$DOC_SRC" <<'FODT'
<?xml version="1.0" encoding="UTF-8"?>
<office:document
  xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
  xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"
  office:version="1.2"
  office:mimetype="application/vnd.oasis.opendocument.text">
 <office:body>
  <office:text>
   <text:p>CAAFS auto_run test fixture</text:p>
   <text:p/>
   <text:p>Generated by QA/autorun/fixtures.sh</text:p>
   <text:p>This window must close by itself when the context goes away.</text:p>
   <text:p/>
   <text:p>--- edit marker ---</text:p>
  </office:text>
 </office:body>
</office:document>
FODT

# 슬라이드 두 장. 두 번째는 pptx 이어보기(아이디어 백로그 6번) 시험에도 쓸 수 있다.
cat > "$PPT_SRC" <<'FODP'
<?xml version="1.0" encoding="UTF-8"?>
<office:document
  xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
  xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"
  xmlns:draw="urn:oasis:names:tc:opendocument:xmlns:drawing:1.0"
  xmlns:svg="urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0"
  xmlns:presentation="urn:oasis:names:tc:opendocument:xmlns:presentation:1.0"
  office:version="1.2"
  office:mimetype="application/vnd.oasis.opendocument.presentation">
 <office:body>
  <office:presentation>
   <draw:page draw:name="slide1">
    <draw:frame svg:x="2cm" svg:y="3cm" svg:width="20cm" svg:height="3cm">
     <draw:text-box><text:p>CAAFS auto_run test fixture</text:p></draw:text-box>
    </draw:frame>
   </draw:page>
   <draw:page draw:name="slide2">
    <draw:frame svg:x="2cm" svg:y="3cm" svg:width="20cm" svg:height="3cm">
     <draw:text-box><text:p>Slide 2</text:p></draw:text-box>
    </draw:frame>
   </draw:page>
  </office:presentation>
 </office:body>
</office:document>
FODP

# ---------------------------------------------------------------------------
# 변환
# ---------------------------------------------------------------------------
# 필터 이름을 명시한다. 확장자만 주면 LibreOffice 가 다른 필터를 고를 때가 있다
# (예: docx 를 Word 2003 XML 로).
convert_to() {
    local src="$1" filter="$2"
    timeout 180 "$SOFFICE" \
        --headless --norestore --nolockcheck --nodefault --nologo \
        "-env:UserInstallation=file://$LO_PROFILE" \
        --convert-to "$filter" --outdir "$WORK" "$src" \
        >>"$CONV_LOG" 2>&1
}

MADE=""
FAILED=""

# 변환 결과를 옮기고 검사한다.
# 변환이 "성공"으로 끝나도 0바이트가 나오는 경우가 있어 크기를 본다.
install_result() {
    local made="$1"
    local name; name="$(basename "$made")"

    if [ ! -f "$made" ]; then
        bad "$name — 변환 결과가 없다"
        FAILED="$FAILED $name"
        return 1
    fi

    local size; size="$(stat -c %s "$made" 2>/dev/null || echo 0)"
    if [ "$size" -lt 512 ]; then
        bad "$name — 파일이 너무 작다 (${size}B). 정상 변환이 아니다"
        FAILED="$FAILED $name"
        return 1
    fi

    mv -f "$made" "$OUT_DIR/$name" || { bad "$name — 옮기기 실패"; return 1; }
    ok "$name  (${size}B)"
    MADE="$MADE $OUT_DIR/$name"
    return 0
}

# 이미 있으면 건너뛴다 (--force 면 무시)
skip_if_exists() {
    local name="$1"
    if [ "$FORCE" -eq 0 ] && [ -s "$OUT_DIR/$name" ]; then
        dim "$name — 이미 있다 (다시 만들려면 --force)"
        MADE="$MADE $OUT_DIR/$name"
        return 0
    fi
    return 1
}

head1 "시험 문서 생성"

if want txt && ! skip_if_exists "probe_memo.txt"; then
    cat > "$OUT_DIR/probe_memo.txt" <<'TXT'
CAAFS auto_run test fixture

Generated by QA/autorun/fixtures.sh
This window must close by itself when the context goes away.

--- edit marker ---
TXT
    ok "probe_memo.txt  ($(stat -c %s "$OUT_DIR/probe_memo.txt" 2>/dev/null || echo '?')B)"
    MADE="$MADE $OUT_DIR/probe_memo.txt"
fi

if want docx && ! skip_if_exists "probe_doc.docx"; then
    convert_to "$DOC_SRC" 'docx:MS Word 2007 XML'
    install_result "$WORK/probe_doc.docx"
fi

if want pdf && ! skip_if_exists "probe_doc.pdf"; then
    convert_to "$DOC_SRC" 'pdf:writer_pdf_Export'
    install_result "$WORK/probe_doc.pdf"
fi

if want pptx && ! skip_if_exists "probe_slides.pptx"; then
    convert_to "$PPT_SRC" 'pptx:Impress MS PowerPoint 2007 XML'
    install_result "$WORK/probe_slides.pptx"
fi

# ---------------------------------------------------------------------------
# --media : 확장자 적용 범위 확인용
# ---------------------------------------------------------------------------
# "auto_run 이 어떤 파일 타입까지 되는가" 를 보려면 문서 말고도 필요하다.
# xdg-open 은 파일 경로만 받고 어떤 프로그램으로 열지는 OS 의 MIME 연결이
# 정한다 — CAAFS 코드는 프로그램을 지정하지 못한다. 그래서 확장자마다
# 연결 프로그램이 있는지부터 확인해야 한다.

# 1x1 PNG. 이미지 뷰어가 열리는지만 보면 되므로 크기는 상관없다.
# base64 로 박아둔다 — ImageMagick 같은 도구에 기대지 않는다.
PNG_BASE64='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=='

if want png && ! skip_if_exists "probe_image.png"; then
    if printf '%s' "$PNG_BASE64" | base64 -d > "$OUT_DIR/probe_image.png" 2>/dev/null \
       && [ -s "$OUT_DIR/probe_image.png" ]; then
        ok "probe_image.png  ($(stat -c %s "$OUT_DIR/probe_image.png" 2>/dev/null || echo '?')B)"
        MADE="$MADE $OUT_DIR/probe_image.png"
    else
        bad "probe_image.png — base64 디코딩 실패"
        FAILED="$FAILED probe_image.png"
        rm -f "$OUT_DIR/probe_image.png"
    fi
fi

# zip 명령은 기본 설치가 아니다. python3 는 이미 필수라 그쪽을 쓴다.
if want zip && ! skip_if_exists "probe_archive.zip"; then
    if python3 - "$OUT_DIR/probe_archive.zip" <<'PY' 2>/dev/null
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("readme.txt", "CAAFS auto_run test fixture\n")
PY
    then
        ok "probe_archive.zip  ($(stat -c %s "$OUT_DIR/probe_archive.zip" 2>/dev/null || echo '?')B)"
        MADE="$MADE $OUT_DIR/probe_archive.zip"
    else
        bad "probe_archive.zip — python3 zipfile 실패"
        FAILED="$FAILED probe_archive.zip"
    fi
fi

# mp4 는 만들 방법이 없다(인코더가 필요). 시스템에 있는 걸 빌려온다.
# 가짜 파일을 만들면 플레이어가 오류 창을 띄워 판정이 더 헷갈린다 —
# 그래서 없으면 만들지 않고 이유를 남긴다.
if want mp4 && ! skip_if_exists "probe_video.mp4"; then
    src_video="$(find /usr/share -name '*.mp4' -o -name '*.webm' -o -name '*.ogv' 2>/dev/null | head -1)"
    if [ -n "$src_video" ]; then
        cp -f "$src_video" "$OUT_DIR/probe_video.${src_video##*.}"
        ok "probe_video.${src_video##*.}  ← $src_video 에서 복사"
        MADE="$MADE $OUT_DIR/probe_video.${src_video##*.}"
    else
        warn "probe_video.mp4 — 시스템에 쓸 만한 영상이 없다. 건너뛴다"
        dim "  가짜 mp4 를 만들면 플레이어가 오류 창을 띄워 판정이 더 헷갈린다."
        dim "  직접 영상 하나를 $OUT_DIR 에 넣고 --file 로 지정해라"
    fi
fi

# 확장자 없는 파일 — xdg-open 이 내용으로 타입을 알아내는지 본다.
if want noext && ! skip_if_exists "probe_noext"; then
    printf 'CAAFS auto_run test fixture (no extension)\n' > "$OUT_DIR/probe_noext"
    ok "probe_noext  (확장자 없음)"
    MADE="$MADE $OUT_DIR/probe_noext"
fi

# ---------------------------------------------------------------------------
# 연결 프로그램 확인
# ---------------------------------------------------------------------------
# 여기가 비어 있으면 xdg-open 이 창을 못 띄운다. 그러면 run.sh 가 "auto_run 실패"
# 로 세는데 원인은 CAAFS 가 아니라 데스크톱 설정이다. 테스트 전에 알아야 한다.
head1 "연결 프로그램 (xdg-open 이 무엇을 띄우는가)"

MISSING_ASSOC=0
if command -v xdg-mime >/dev/null 2>&1; then
    for f in $MADE; do
        mime="$(file --mime-type -b "$f" 2>/dev/null || echo '?')"
        app="$(xdg-mime query default "$mime" 2>/dev/null)"
        if [ -n "$app" ]; then
            ok "$(basename "$f")  ->  $app"
        else
            MISSING_ASSOC=1
            bad "$(basename "$f")  ->  연결 프로그램 없음 (mime: $mime)"
        fi
    done
    [ "$MISSING_ASSOC" -eq 1 ] && {
        echo ""
        warn "연결 프로그램이 없는 확장자가 있다. 그 회차는 창이 안 뜨는 게 당연하다"
        warn "CAAFS 결함이 아니라 데스크톱 설정 문제다 — 앱을 설치하거나 기본앱을 지정해라"
    }
else
    warn "xdg-mime 이 없다 — 연결 프로그램을 확인할 수 없다"
fi

# ---------------------------------------------------------------------------
# 마무리
# ---------------------------------------------------------------------------
head1 "결과"

n_made="$(printf '%s' "$MADE" | wc -w)"

if [ -n "$FAILED" ]; then
    bad "실패:$FAILED"
    cp -f "$CONV_LOG" "$OUT_DIR/convert.log" 2>/dev/null && \
        dim "변환 로그를 남겼다: $OUT_DIR/convert.log"
fi

ok "시험 문서 ${n_made}개 — $OUT_DIR"
echo ""
dim "다음: bash QA/autorun/run.sh --only 1     (1번 회차만 먼저 확인)"

[ -n "$FAILED" ] && exit 1
exit 0
