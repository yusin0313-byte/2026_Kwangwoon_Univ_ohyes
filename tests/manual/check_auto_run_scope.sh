#!/usr/bin/env bash
# 자동 실행(auto_run) 적용 범위 확인 -- 반자동 스크립트.
#
# xdg-open은 파일 경로 하나만 받고 어떤 프로그램으로 열지는 OS의 기본 프로그램
# 설정(MIME 타입 연결)에 맡깁니다 -- CAAFS 코드는 프로그램을 지정하지 못합니다.
# 그래서 "적용 범위 확인"은 결국 "어떤 파일 타입까지 자동 실행이 되는가"를
# 하나씩 확인하는 일이고, 실제로 맞는 프로그램이 떴는지는 화면으로 봐야 합니다
# (GUI 앱이 뜨는 걸 셸 스크립트가 완전히 대신 확인할 방법이 없습니다).
#
# 이 스크립트가 자동으로 하는 일: 폴더 안의 파일/폴더마다 항상 매치되는
# auto_run 정책을 걸고, external_app.py의 갱신 주기(10초)만큼 기다린 뒤,
# 새 창이 떴는지 wmctrl로 대략적인 신호만 확인합니다. 최종 판정(맞는
# 프로그램이 떴는지)은 사람이 직접 봐야 합니다.
#
# 사용법:
#   1. context_aggregator + external_app.py가 이미 떠 있어야 합니다
#      (`./test.sh run` 또는 `./test.sh webui` 등으로 미리 띄워두세요).
#   2. 실제 데스크톱 세션(DISPLAY 설정됨)에서 실행해야 합니다 -- GUI 앱이
#      실제로 뜨는지 봐야 하니까요.
#   3. 아래 TEST_DIR에 확인하고 싶은 실제 파일들을 미리 넣어두세요
#      (.pdf, .pptx, .docx, .txt, .png, .mp4, .zip, 확장자 없는 파일,
#      그리고 폴더 하나 -- 체크리스트는 이 스크립트 상단 주석 참고).
#   4. ./tests/manual/check_auto_run_scope.sh 실행.

set -uo pipefail # -e 안 씀: 파일 하나가 실패해도 나머지 케이스는 계속 확인해야 함

DATA_DIR="${CAAFS_DATA_ROOT:-/tmp/fuse_root}"
TEST_DIR="$DATA_DIR/auto_run_scope_check"
XATTR_KEY="user.cafs.policy"

need_cmd() {
    if ! command -v "$1" >/dev/null 2>&1; then
        printf '%s 명령을 찾을 수 없습니다. (sudo apt install %s)\n' "$1" "$2" >&2
        exit 1
    fi
}

need_cmd setfattr attr
need_cmd getfattr attr

mkdir -p "$TEST_DIR"

echo "테스트 대상 폴더: $TEST_DIR"
echo "여기에 확인하고 싶은 파일들을 미리 넣어두세요:"
echo "  문서: .pdf .pptx .docx .txt / 이미지: .png .jpg / 동영상: .mp4 / 압축: .zip"
echo "  + 확장자 없는 파일(기본 프로그램 못 찾을 때 어떻게 되는지 확인용) + 폴더 하나"
echo ""
echo "지금 폴더 안 목록:"
ls -la "$TEST_DIR"
echo ""
read -r -p "파일들을 다 넣으셨으면 Enter를 누르세요... " _

have_wmctrl=0
command -v wmctrl >/dev/null 2>&1 && have_wmctrl=1
[ "$have_wmctrl" -eq 0 ] && echo "[안내] wmctrl이 없어서 창 개수 변화 신호는 못 잡습니다 (sudo apt install wmctrl 권장). 그래도 진행은 합니다."

counter=0
for entry in "$TEST_DIR"/*; do
    [ -e "$entry" ] || continue
    counter=$((counter + 1))
    rule_id="scope_check_${counter}"
    policy="${rule_id}|X|X|X|X|X|X|X|auto_run"

    before_windows=0
    [ "$have_wmctrl" -eq 1 ] && before_windows=$(wmctrl -l | wc -l)

    if ! setfattr -n "$XATTR_KEY" -v "$policy" "$entry" 2>/dev/null; then
        echo "[SKIP] $entry: setfattr 실패 (권한/파일시스템 xattr 지원 확인)"
        continue
    fi

    echo ""
    echo "[$entry] 정책 걸어둠 (rule_id=$rule_id). external_app.py가 최대 10초 안에 감지해서 열어야 합니다 -- 화면을 봐주세요."
    sleep 15

    if [ "$have_wmctrl" -eq 1 ]; then
        after_windows=$(wmctrl -l | wc -l)
        if [ "$after_windows" -gt "$before_windows" ]; then
            echo "  [신호 감지] 새 창이 뜬 것 같습니다 (창 개수 ${before_windows} -> ${after_windows})."
        else
            echo "  [신호 없음] 새 창이 안 잡혔습니다 -- 기본 프로그램이 없거나 실행 실패일 수 있습니다."
        fi
    fi

    read -r -p "  '$entry'가 올바른 프로그램으로 실제로 열렸나요? [y/n/스킵은 그냥 Enter]: " confirmed
    case "$confirmed" in
        y|Y) echo "  -> PASS: $entry" ;;
        n|N) echo "  -> FAIL: $entry (기대한 프로그램으로 안 열림 또는 안 열림)" ;;
        *) echo "  -> SKIP: $entry (미확인)" ;;
    esac

    # 다음 케이스에 영향 안 주도록 정책 제거
    setfattr -x "$XATTR_KEY" "$entry" 2>/dev/null || true
done

echo ""
echo "전체 확인 끝. 위에 출력된 PASS/FAIL/SKIP 목록을 그대로 결과 기록에 옮기시면 됩니다."
