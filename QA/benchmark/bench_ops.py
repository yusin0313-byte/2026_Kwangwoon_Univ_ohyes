#!/usr/bin/env python3
"""시스템 콜 지연 측정 작업자. micro.sh 가 모드·그룹마다 별도 프로세스로 부른다.

QA-LEVEL: L2
QA-WHAT:  open/stat/read/write/create/rename/readdir, 작은 파일 대량 처리, 정책 확장성 대상 접근의
          호출당 지연을 CSV 한 줄씩 기록
QA-NEEDS: python3
QA-RUN:   micro.sh 가 부른다

측정 원칙
- 시각은 time.monotonic_ns() (CLOCK_MONOTONIC). 호출 하나를 감싸 잰다.
- 측정 구간에서는 gc 를 끈다 — 파이썬 GC 정지가 꼬리 지연(p99)에 섞이지 않게.
- 예열 반복은 status=warmup 으로 같이 남기고 분석에서 뺀다(버린 사실이 남게).
- 매 반복 파일을 새로 open 한다. 데몬이 keep_cache 를 켜지 않으므로 open 때 커널 페이지
  캐시가 무효화되어 read 가 데몬까지 간다. 같은 fd 를 다시 읽으면 데몬을 안 거친다(E27).
- 그룹을 프로세스로 나누는 이유: 데몬의 copy_hint 는 "정책 파일을 읽기로 연 pid 가 5초 안에
  만든 새 파일" 에 정책을 붙인다. 읽기와 생성을 한 프로세스에서 하면 생성 측정에
  setxattr 비용이 섞인다. 그래서 write 계열과 read 계열은 항상 다른 프로세스다.
"""

import argparse
import csv
import gc
import os
import sys
import time

HEADER = ["kind", "mode", "metric", "level", "round", "iteration",
          "start_ns", "end_ns", "duration_ns", "status", "detail"]

SMALL_DIRS = 100       # 작은 파일을 나눠 담을 하위 폴더 수
SMALL_SIZE = 4096      # 작은 파일 크기(바이트)
CHUNK = 1024 * 1024


class Recorder:
    def __init__(self, path, kind, mode, rnd):
        new_file = not os.path.exists(path) or os.path.getsize(path) == 0
        self.fp = open(path, "a", newline="", encoding="utf-8")
        self.writer = csv.writer(self.fp, lineterminator="\n")
        if new_file:
            self.writer.writerow(HEADER)
        self.kind, self.mode, self.round = kind, mode, rnd

    def timed(self, metric, level, runs, warmup, action):
        """action(i) 를 warmup+runs 번 부르고 각각의 지연을 기록한다."""
        rows = []
        gc.collect()
        gc.disable()
        try:
            for i in range(-warmup + 1, runs + 1):
                status, detail = ("warmup" if i <= 0 else "ok"), ""
                start = time.monotonic_ns()
                try:
                    action(i)
                except Exception as exc:  # 실패도 남긴다 — 분석에서 실패 수로 센다
                    status, detail = "error", f"{type(exc).__name__}: {exc}"
                end = time.monotonic_ns()
                rows.append([self.kind, self.mode, metric, level, self.round, i,
                             start, end, end - start, status, detail])
        finally:
            gc.enable()
        self.writer.writerows(rows)   # 측정 중에는 디스크에 안 쓴다

    def close(self):
        self.fp.close()


# ---------------------------------------------------------------- 단일 작업
def op_open_close(path):
    def action(_):
        os.close(os.open(path, os.O_RDONLY))
    return action


def op_stat(path):
    return lambda _: os.stat(path)


def op_read(path, length):
    def action(_):
        fd = os.open(path, os.O_RDONLY)
        try:
            remaining = length
            while remaining > 0:
                chunk = os.read(fd, min(CHUNK, remaining))
                if not chunk:
                    break
                remaining -= len(chunk)
        finally:
            os.close(fd)
    return action


def op_readdir(path):
    return lambda _: os.listdir(path)


def group_read(rec, root, runs, warmup):
    data = os.path.join(root, "data")
    rec.timed("open_close", "", runs, warmup, op_open_close(os.path.join(data, "f_4k.bin")))
    rec.timed("stat", "", runs, warmup, op_stat(os.path.join(data, "f_4k.bin")))
    rec.timed("read_4k", "", runs, warmup, op_read(os.path.join(data, "f_4k.bin"), 4096))
    rec.timed("read_1m", "", runs, warmup, op_read(os.path.join(data, "f_1m.bin"), CHUNK))
    rec.timed("readdir_100", "", runs, warmup, op_readdir(os.path.join(data, "dir_100")))


def group_write(rec, root, runs, warmup):
    scratch = os.path.join(root, "scratch")
    pid = os.getpid()

    def create_unlink(i):
        path = os.path.join(scratch, f"cu_{pid}_{i}")
        os.close(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600))
        os.unlink(path)

    payload = b"w" * 4096

    def write_4k(i):
        path = os.path.join(scratch, f"w4_{pid}_{i % 8}")
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        try:
            os.write(fd, payload)
        finally:
            os.close(fd)

    rec.timed("create_unlink", "", runs, warmup, create_unlink)
    rec.timed("write_4k", "", runs, warmup, write_4k)

    # rename 은 원본을 미리 만들고 rename 호출만 잰다.
    for i in range(-warmup + 1, runs + 1):
        with open(os.path.join(scratch, f"rn_{pid}_{i}"), "wb") as fp:
            fp.write(b"r")

    def rename(i):
        os.rename(os.path.join(scratch, f"rn_{pid}_{i}"), os.path.join(scratch, f"rd_{pid}_{i}"))

    rec.timed("rename", "", runs, warmup, rename)
    for name in os.listdir(scratch):
        if name.startswith((f"rd_{pid}_", f"rn_{pid}_", f"w4_{pid}_")):
            os.unlink(os.path.join(scratch, name))


def group_heavy_read(rec, root, runs, warmup, large_mib):
    """대용량 순차 읽기. 1회가 무거우므로 반복이 적다."""
    big = os.path.join(root, "data", "f_big.bin")
    rec.timed("seq_read_big", large_mib, runs, warmup, op_read(big, large_mib * CHUNK))


def group_heavy_write(rec, root, runs, warmup, large_mib):
    """대용량 순차 쓰기+fsync. 읽기와 다른 프로세스에서 돌린다 — 정책 걸린 큰 파일을 읽은
    직후 같은 pid 로 새 파일을 만들면 copy_hint 가 정책을 붙인다(2026-10-19 --quick 에서 실제로 2줄 났다)."""
    scratch = os.path.join(root, "scratch")
    block = b"s" * CHUNK

    def seq_write(i):
        path = os.path.join(scratch, f"big_{os.getpid()}_{i}")
        try:
            with open(path, "wb", buffering=0) as fp:
                for _ in range(large_mib):
                    fp.write(block)
                os.fsync(fp.fileno())   # 페이지 캐시에만 쓰고 끝나는 것을 막는다
        finally:
            if os.path.exists(path):
                os.unlink(path)

    rec.timed("seq_write_big_fsync", large_mib, runs, warmup, seq_write)


# ------------------------------------------------- 작은 파일 대량 처리(FAST'17 files-*)
def small_paths(root, mode, rnd, count):
    # plain 과 nopol 은 같은 백킹 폴더를 쓰므로 모드 이름을 경로에 넣어 겹치지 않게 한다.
    base = os.path.join(root, "small", f"{mode}_r{rnd}")
    return base, [os.path.join(base, f"d{i % SMALL_DIRS:03d}", f"f{i:06d}") for i in range(count)]


def group_small(rec, root, phase, count):
    """phase 마다 파일 하나당 지연을 기록한다. level 에 파일 수를 남긴다."""
    base, paths = small_paths(root, rec.mode, rec.round, count)
    payload = b"s" * SMALL_SIZE

    if phase == "create":
        for d in range(SMALL_DIRS):
            os.makedirs(os.path.join(base, f"d{d:03d}"), exist_ok=True)

        def action(i):
            fd = os.open(paths[i - 1], os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            try:
                os.write(fd, payload)
            finally:
                os.close(fd)
        rec.timed("small_create", count, count, 0, action)
    elif phase == "read":
        def read_one(i):
            fd = os.open(paths[i - 1], os.O_RDONLY)
            try:
                os.read(fd, SMALL_SIZE)
            finally:
                os.close(fd)
        rec.timed("small_read", count, count, 0, read_one)
        rec.timed("small_stat", count, count, 0, lambda i: os.stat(paths[i - 1]))
    elif phase == "unlink":
        rec.timed("small_unlink", count, count, 0, lambda i: os.unlink(paths[i - 1]))
        for d in range(SMALL_DIRS):
            os.rmdir(os.path.join(base, f"d{d:03d}"))
        os.rmdir(base)


# ------------------------------------------------- 정책 확장성(깊이·줄 수·조건 종류)
def group_scale(rec, targets, runs, warmup):
    """targets: 'metric:level:path' 목록. 각 대상에 open+read1+close 와 stat 을 잰다."""
    for spec in targets:
        metric, level, path = spec.split(":", 2)
        rec.timed(metric + "_open", level, runs, warmup, op_read(path, 1))
        rec.timed(metric + "_stat", level, runs, warmup, op_stat(path))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--csv", required=True)
    p.add_argument("--kind", default="py")
    p.add_argument("--mode", required=True)
    p.add_argument("--round", type=int, required=True)
    p.add_argument("--group", required=True,
                   choices=["read", "write", "heavy-read", "heavy-write", "small-create", "small-read",
                            "small-unlink", "scale"])
    p.add_argument("--root", default="")
    p.add_argument("--runs", type=int, default=100)
    p.add_argument("--warmup", type=int, default=10)
    p.add_argument("--large-mib", type=int, default=64)
    p.add_argument("--count", type=int, default=2000)
    p.add_argument("--target", action="append", default=[])
    a = p.parse_args()

    rec = Recorder(a.csv, a.kind, a.mode, a.round)
    try:
        if a.group == "read":
            group_read(rec, a.root, a.runs, a.warmup)
        elif a.group == "write":
            group_write(rec, a.root, a.runs, a.warmup)
        elif a.group == "heavy-read":
            group_heavy_read(rec, a.root, a.runs, a.warmup, a.large_mib)
        elif a.group == "heavy-write":
            group_heavy_write(rec, a.root, a.runs, a.warmup, a.large_mib)
        elif a.group.startswith("small-"):
            group_small(rec, a.root, a.group.split("-", 1)[1], a.count)
        elif a.group == "scale":
            group_scale(rec, a.target, a.runs, a.warmup)
    finally:
        rec.close()


if __name__ == "__main__":
    sys.exit(main())
