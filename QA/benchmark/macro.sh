#!/usr/bin/env bash
#
# CAAFS 매크로 벤치마크(M5) — 실사용에 가까운 작업의 전체 소요 시간과 데몬 CPU(M8)
#
# QA-LEVEL: L2
# QA-WHAT:  압축 풀기(tar xf)·전체 목록(ls -lR)·전체 읽기(cat)·폴더 복사(cp -r)·삭제(rm -rf)를
#           plain / nopol / pol(폴더 정책 상속) 세 조건에서 라운드 교차로 잰다.
#           soffice 가 있으면 문서 변환(열기+쓰기)도 잰다.
# QA-NEEDS: Linux, fuse3, tar, python3(posix_ipc). 스택이 떠 있으면 안 된다.
# QA-RUN:   bash QA/benchmark/macro.sh              (기본 3라운드, 약 10~15분)
#           bash QA/benchmark/macro.sh --quick      (점검용)
#
# 설계 메모
# - 원본 트리는 시드 고정으로 매번 같게 만든다(파일 수·크기 분포 재현). 실제 소스 트리는
#   버전마다 구성이 달라 다른 실행과 비교가 안 된다.
# - 컴파일 벤치마크는 쓰지 않는다. CPU 작업이 대부분이라 FS 오버헤드를 가린다(TOS'08:
#   읽기를 32배 느리게 해도 2~5%만 늘었다).
# - soffice 변환은 프로그램 기동 시간이 대부분이다. "체감" 지표로만 보고 오버헤드(%)로
#   해석하지 않는다. LibreOffice 가 이미 떠 있으면 단일 인스턴스에 붙어 측정이 틀어지므로 건너뛴다.
# - pol 조건은 작업 폴더 위에 불일치 정책을 하나 걸어 모든 파일이 부모 상속으로 판정되게 한다.

source "$(dirname "${BASH_SOURCE[0]}")/bench_lib.sh"

ROUNDS=3          # 조건 3개 — 3의 배수여야 순서가 고르게 돈다
FILES=1000         # FUSE 요청이 수 ms 라(2026-10-19 --quick 실측) 3000 이면 1시간을 넘는다
OUTPUT_ROOT=""
DO_SOFFICE=1
while [ $# -gt 0 ]; do
    case "$1" in
        --rounds) ROUNDS="$2"; shift 2 ;;
        --files) FILES="$2"; shift 2 ;;
        --no-soffice) DO_SOFFICE=0; shift ;;
        --daemon-debug) DAEMON_DEBUG=1; shift ;;
        --output) OUTPUT_ROOT="$2"; shift 2 ;;
        --quick) ROUNDS=3; FILES=100; shift ;;
        -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
        *) printf '알 수 없는 옵션: %s\n' "$1" >&2; exit 2 ;;
    esac
done

bl_preflight_isolated
bl_need_cmd tar
if [ "$DO_SOFFICE" -eq 1 ]; then
    if ! command -v soffice >/dev/null 2>&1; then
        DO_SOFFICE=0; echo '[안내] soffice 가 없어 문서 변환 측정은 건너뜁니다.'
    elif pgrep -f 'soffice\.bin' >/dev/null 2>&1; then
        DO_SOFFICE=0; echo '[안내] LibreOffice 가 이미 떠 있어 문서 변환 측정은 건너뜁니다(단일 인스턴스).'
    fi
fi

WORK_TMP=""
rm_work_tmp() { [ -n "$WORK_TMP" ] && [[ "$WORK_TMP" == /tmp/caafs_bench_work_* ]] && rm -rf -- "$WORK_TMP"; return 0; }
EXTRA_CLEANUP=rm_work_tmp
trap bl_cleanup EXIT INT TERM

bl_init_run macro "$OUTPUT_ROOT"
echo "rounds=$ROUNDS files=$FILES soffice=$DO_SOFFICE daemon_debug=$DAEMON_DEBUG" | tee "$OUT_DIR/parameters.txt"
bl_collect_env before
bl_context_start
bl_daemon_start

# ---------------------------------------------------------------- 원본 트리(시드 고정)
WORK_TMP="$(mktemp -d /tmp/caafs_bench_work_XXXXXX)"
bl_log "원본 트리 생성: 파일 $FILES 개"
python3 - "$WORK_TMP/src" "$FILES" <<'PY'
import os, random, sys
root, count = sys.argv[1], int(sys.argv[2])
rng = random.Random(20261019)          # 시드 고정 — 실행마다 같은 트리
dirs = [root]
for i in range(max(1, count // 30)):   # 폴더당 평균 30개 안팎, 최대 깊이 4
    parent = rng.choice(dirs)
    if parent.count(os.sep) - root.count(os.sep) >= 4:
        parent = root
    d = os.path.join(parent, f"dir{i:04d}")
    os.makedirs(d, exist_ok=True)
    dirs.append(d)
for i in range(count):
    # 소스 트리와 비슷한 크기 분포: 대부분 수 KB, 가끔 수백 KB (로그정규, 상한 1 MiB)
    size = min(int(rng.lognormvariate(8.3, 1.3)), 1 << 20)
    with open(os.path.join(rng.choice(dirs), f"f{i:05d}.dat"), "wb") as fp:
        fp.write(rng.randbytes(size) if hasattr(rng, "randbytes") else os.urandom(size))
PY
tar -C "$WORK_TMP" -cf "$WORK_TMP/src.tar" src
du -sh "$WORK_TMP/src" | sed 's/^/원본 크기: /' | tee -a "$OUT_DIR/parameters.txt"
if [ "$DO_SOFFICE" -eq 1 ]; then
    python3 -c "print('CAAFS benchmark document\n' * 2000)" >"$WORK_TMP/doc.txt"
fi

mkdir -p "$BACKING_DIR/m_nopol" "$BACKING_DIR/m_pol"
bl_set_policy "$BACKING_DIR/m_pol" 'bm|X|X|de:ad:be:ef:00:01|X|X|X|X|deny|false|mode:match'
if [ "$DO_SOFFICE" -eq 1 ]; then
    for d in m_nopol m_pol; do cp "$WORK_TMP/doc.txt" "$BACKING_DIR/$d/doc.txt"; done
    # 첫 실행은 사용자 프로필을 만드느라 느리다 — 측정 전에 한 번 돌려 둔다(기록 안 함).
    soffice --headless --convert-to docx --outdir "$WORK_TMP" "$WORK_TMP/doc.txt" >/dev/null 2>&1 || true
fi

base_of() {
    case "$1" in
        plain) echo "$BACKING_DIR/m_nopol" ;;
        nopol) echo "$VIEW_DIR/m_nopol" ;;
        pol)   echo "$VIEW_DIR/m_pol" ;;
    esac
}

CSV="$RAW_DIR/macro.csv"
echo 'kind,mode,metric,level,round,iteration,start_ns,end_ns,duration_ns,status,detail,daemon_cpu_s,daemon_vol_ctxsw,daemon_nonvol_ctxsw' >"$CSV"

# 작업 하나를 재고 같은 구간의 데몬 CPU·문맥 전환 증가분을 같이 남긴다.
#   $1=모드 $2=작업 이름 $3=라운드, 나머지 = 실행할 명령
run_task() {
    local mode="$1" metric="$2" rnd="$3"; shift 3
    local before after t0 t1 status=ok
    sync                                   # 앞 작업의 지연 쓰기가 섞이지 않게
    before=$(python3 "$BENCH_DIR/cpu_sampler.py" snapshot "$DAEMON_PID")
    t0=$(date +%s%N)
    "$@" >/dev/null 2>>"$OUT_DIR/task_errors.log" || status=error
    t1=$(date +%s%N)
    after=$(python3 "$BENCH_DIR/cpu_sampler.py" snapshot "$DAEMON_PID")
    read -r c0 v0 n0 <<<"$before"
    read -r c1 v1 n1 <<<"$after"
    printf 'macro,%s,%s,%s,%s,1,%s,%s,%s,%s,,%s,%s,%s\n' "$mode" "$metric" "$FILES" "$rnd" \
        "$t0" "$t1" "$((t1 - t0))" "$status" \
        "$(python3 -c "print(round($c1-$c0,2))")" "$((v1 - v0))" "$((n1 - n0))" >>"$CSV"
}

for ((r = 1; r <= ROUNDS; r++)); do
    order=$(bl_rotate $((r - 1)) plain nopol pol)
    bl_log "라운드 $r/$ROUNDS — 순서: $order"
    for mode in $order; do
        base="$(base_of "$mode")"
        dest="$base/x_${mode}_$r"
        copy="$base/c_${mode}_$r"
        mkdir -p "$dest"
        # -m: 파일 시각을 복원하지 않는다. 데몬에 utimens 콜백이 없어(N24) 마운트에서는 시각 복원이
        #     ENOSYS 로 실패하고 tar 가 오류로 끝난다. 세 조건이 같은 일을 하도록 plain 에도 똑같이 쓴다.
        run_task "$mode" tar_extract "$r" tar -m -C "$dest" -xf "$WORK_TMP/src.tar"
        run_task "$mode" ls_lR "$r" ls -lR "$dest"
        run_task "$mode" read_all "$r" bash -c 'find "$1" -type f -exec cat {} + >/dev/null' _ "$dest"
        run_task "$mode" cp_r "$r" cp -r "$dest" "$copy"
        run_task "$mode" rm_rf "$r" rm -rf "$dest" "$copy"
        if [ "$DO_SOFFICE" -eq 1 ]; then
            run_task "$mode" soffice_convert "$r" \
                soffice --headless --convert-to docx --outdir "$base" "$base/doc.txt"
            rm -f "$base/doc.docx"
        fi
    done
done

bl_sanity_counts
bl_collect_env after
python3 "$BENCH_DIR/analyze.py" "$OUT_DIR" || bl_log '[경고] 분석 실패 — 원자료는 raw/ 에 있다'
bl_log "완료: $OUT_DIR/summary.md"
