#!/usr/bin/env bash
#
# 중단된 벤치마크가 남긴 것 찾기·지우기
#
# QA-LEVEL: L2
# QA-WHAT:  kill -9·전원 차단 등으로 정리 함수가 못 돈 벤치마크의 잔여물(마운트·임시 폴더·
#           가짜 프로세스·reaction 대상)을 찾는다. --fix 면 지운다
# QA-NEEDS: Linux
# QA-RUN:   bash QA/benchmark/cleanup_leftovers.sh          (목록만 — 아무것도 안 지운다)
#           bash QA/benchmark/cleanup_leftovers.sh --fix    (지운다)
#
# 지우는 것은 벤치마크 고정 접두사가 붙은 것뿐이다:
#   /tmp/caafs_bench_mount_*   /tmp/caafs_bench_work_*   /tmp/fuse_root/.bench_*
#   /tmp/fuse_root/.caafs_bench_reaction   /tmp/caafs_bench_proc_sleep(프로세스·파일)
# 공유 메모리(/dev/shm/caafs_*)는 실제 스택 것일 수 있어 지우지 않고 알려만 준다.
# 결과 폴더(QA/.artifacts/benchmark/)는 건드리지 않는다.

FIX=0
[ "${1:-}" = "--fix" ] && FIX=1
found=0

say() { printf '%s\n' "$*"; }

# 1) 벤치마크 마운트(마운트 해제 → 폴더 삭제)
for m in /tmp/caafs_bench_mount_*; do
    [ -e "$m" ] || continue
    found=1
    if mountpoint -q "$m" 2>/dev/null; then
        say "마운트 남음: $m"
        [ "$FIX" -eq 1 ] && { fusermount3 -uz "$m" 2>/dev/null || fusermount -uz "$m" 2>/dev/null; }
    else
        say "빈 마운트 폴더: $m"
    fi
    [ "$FIX" -eq 1 ] && rmdir -- "$m" 2>/dev/null
done

# 2) 벤치마크 데몬·aggregator(벤치마크 마운트 지점을 인자로 가진 것만)
for pid in $(pgrep -f 'caafs_daemon /tmp/caafs_bench_mount_' 2>/dev/null); do
    found=1; say "벤치마크 데몬 남음: PID $pid"
    [ "$FIX" -eq 1 ] && kill -TERM "$pid" 2>/dev/null
done
# purefuse.sh 가 띄운 순수 FUSE 기준선 데몬(bin/pure_fuse 경로로 구분한다)
for pid in $(pgrep -f 'benchmark/bin/pure_fuse ' 2>/dev/null); do
    found=1; say "순수 FUSE 기준선 데몬 남음: PID $pid"
    [ "$FIX" -eq 1 ] && kill -TERM "$pid" 2>/dev/null
done
# pipeline.sh 가 띄운 aggregator — script 래퍼의 기록 파일 이름(aggregator.typescript)으로 구분한다
for pid in $(pgrep -f 'aggregator\.typescript' 2>/dev/null); do
    found=1; say "pipeline 용 aggregator 남음: 래퍼 PID $pid"
    if [ "$FIX" -eq 1 ]; then
        pkill -TERM -P "$pid" 2>/dev/null
        kill -TERM "$pid" 2>/dev/null
    fi
done
for pid in $(pgrep -f 'bench_context.py --loop' 2>/dev/null); do
    found=1; say "문맥 갱신기 남음: PID $pid"
    [ "$FIX" -eq 1 ] && kill -TERM "$pid" 2>/dev/null
done
for pid in $(pgrep -f 'cpu_sampler.py watch' 2>/dev/null); do
    found=1; say "CPU 표본기 남음: PID $pid"
    [ "$FIX" -eq 1 ] && kill -TERM "$pid" 2>/dev/null
done
for pid in $(pgrep -f '^/tmp/caafs_bench_proc_sleep' 2>/dev/null); do
    found=1; say "reaction 가짜 프로세스 남음: PID $pid"
    [ "$FIX" -eq 1 ] && kill -TERM "$pid" 2>/dev/null
done

# 3) 임시 폴더·파일
for d in /tmp/caafs_bench_work_* /tmp/fuse_root/.bench_* /tmp/fuse_root/.caafs_bench_reaction \
         /tmp/caafs_bench_proc_sleep; do
    [ -e "$d" ] || continue
    found=1; say "임시 파일/폴더 남음: $d ($(du -sh "$d" 2>/dev/null | cut -f1))"
    [ "$FIX" -eq 1 ] && rm -rf -- "$d"
done

# 4) 공유 메모리 — 알려만 준다
if [ -e /dev/shm/caafs_context ] || [ -e /dev/shm/sem.caafs_sema ]; then
    if pgrep -f '(^|/)context_aggregator([[:space:]]|$)' >/dev/null 2>&1; then
        say "공유 메모리 있음 — context_aggregator 가 떠 있으니 실제 스택 것이다(정상)."
    else
        found=1
        say "공유 메모리 남음(수집기 없음): /dev/shm/caafs_context 또는 sem.caafs_sema"
        say "  실제 스택을 안 띄웠다면: python3 QA/tools/fake_context.py --unlink"
    fi
fi

if [ "$found" -eq 0 ]; then
    say "남은 것 없음."
elif [ "$FIX" -eq 0 ]; then
    say ""
    say "지우려면: bash QA/benchmark/cleanup_leftovers.sh --fix"
else
    say ""
    say "정리했다. 다시 확인: bash QA/benchmark/cleanup_leftovers.sh"
fi
