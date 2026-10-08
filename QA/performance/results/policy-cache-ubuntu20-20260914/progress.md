# CAAFS inherited policy cache performance progress

- Evaluation root: /var/tmp/caafs-policy-cache-perf-WOr9OnjL
- Repository: /var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo
- Result root: /var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo/QA/performance/results/policy-cache-ubuntu20-20260914
- Progress file: /var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo/QA/performance/results/policy-cache-ubuntu20-20260914/progress.md
- Target branch: codex/cache-inherited-policy
- Evaluated candidate commit: 042faa32344fcc561f7340830fb9ed9e8e01bb31
- Resume rule: validate existing raw CSV counts and integrity before reusing; do not delete partial data.

## 2026-09-14 initial checks

- [x] `ssh caafs-ubuntu` connectivity: hostname `ubuntu`, kernel `5.15.0-139-generic`
- [x] Clean single-branch clone created
- [x] `git fetch` completed
- [x] HEAD and origin tip both `042faa32344fcc561f7340830fb9ed9e8e01bb31`
- [x] Required correctness commit is an ancestor of evaluated HEAD
- [x] Initial git status clean
- [x] Existing performance process check: none
- [!] Conflicting `context_aggregator` found: PID 75207, wrapper PID 75205, elapsed about 4d12h, 0.0% CPU, mapped old unlinked IPC
- [!] Named `/dev/shm/caafs_context` and `/dev/shm/sem.caafs_sema` exist; no deletion or rename performed
- [x] Initial TERM attempt was blocked pending explicit approval; approval was later received and recorded below

## 2026-09-13 22:15 PDT conflict cleanup and smoke

- [x] User explicitly approved terminating only PID 75205 and PID 75207
- [x] Sent SIGTERM to both PIDs and verified both exited
- [x] Verified no process had the named IPC files open
- [x] Preserved, rather than deleted, prior IPC as `/dev/shm/caafs_context.pre_perf_WOr9OnjL` and `/dev/shm/sem.caafs_sema.pre_perf_WOr9OnjL`
- [x] cache-off smoke: 2 warmups + 3 official samples per depth, zero failures
- [x] cache-on smoke: 2 warmups + 3 official samples per depth, zero failures
- [x] daemon environment evidence: cache-off `CAAFS_POLICY_CACHE=0`; cache-on `CAAFS_POLICY_CACHE=1`
- [x] smoke cleanup verified: no evaluation daemon, mount, or named evaluation IPC left behind

## Pending

- [x] Capture full Ubuntu/hardware/tool environment: `environment-before.txt`
- [x] Clean build: `logs/build.log`
- [x] `make test`: exit 0, including 94 Python tests; `logs/test.log`
- [x] Add/review minimal performance runner controls; only `QA/performance/run_performance_eval.sh` modified
- [x] `bash -n`, `--help`, and `git diff --check`: passed; `logs/runner-help.log`
- [x] Short mounted FUSE smoke and raw sample-count validation
- [x] cache-off warmup 50 + 4x1000 official
- [x] cache-on warmup 50 + 4x1000 official
- [x] separate cache profile diagnostics
- [x] raw validation and statistics
- [x] final report written
- [x] local commit prepared with message `perf: record inherited policy cache benchmark`

## Official cache-off run

- Command: `bash QA/performance/run_performance_eval.sh --policy-cache off --warmup 50 --runs 1000 --only-inheritance-depth --output QA/performance/results/policy-cache-ubuntu20-20260914/cache-off`
- Run directory: `/var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo/QA/performance/results/policy-cache-ubuntu20-20260914/cache-off/perf_cache_off_20260913_221719_790955`
- Daemon evidence: `CAAFS_POLICY_CACHE=0`
- Official raw rows: 4,000 plus one header; warmup rows: 200 plus one header
- Summary reports 1,000 valid and zero failures at each depth
- Completed with exit status 0
- Between-mode state: `environment-between-modes.txt`

## Runner changes prepared

- `--policy-cache on|off` passes `CAAFS_POLICY_CACHE=1|0` explicitly to the daemon.
- `--warmup N` writes warmup rows only to `warmup/inheritance_depth.csv`.
- `--only-inheritance-depth` limits fixtures and measurements to depths 1, 5, 10, 20.
- `--policy-cache-profile` enables counters only for the separate diagnostic run.
- Official mode unsets trace, readdir profile, and cache profile variables.
- `/proc/<daemon-pid>/environ` evidence is copied into each execution log.
- The aggregator preflight now uses full command-line matching because Linux truncates `comm` to 15 characters.

## Official cache-on run

- Command: `bash QA/performance/run_performance_eval.sh --policy-cache on --warmup 50 --runs 1000 --only-inheritance-depth --output QA/performance/results/policy-cache-ubuntu20-20260914/cache-on`
- Run directory: `/var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo/QA/performance/results/policy-cache-ubuntu20-20260914/cache-on/perf_cache_on_20260913_222205_791736`
- Daemon evidence: `CAAFS_POLICY_CACHE=1`
- Official raw rows: 4,000 plus one header; warmup rows: 200 plus one header
- Summary reports 1,000 valid and zero failures at each depth
- Completed with exit status 0

## Validation and confirmation

- [x] Official pair: exactly 8,000 valid samples; zero failures; `analysis/validation.json` PASS
- [x] High Firefox load observed, so original results were preserved and a reverse-order confirmation was added
- [x] Reverse order cache-on then cache-off: exactly 8,000 separate valid samples; zero failures; `analysis-reverse/validation.json` PASS
- [x] Profile attach diagnostic: 15 repetitions per depth, 60 total, outside official timing
- [x] Profile counters: node_hits=6422, node_misses=49, route_hits=979, route_misses=49, invalidations=0, evictions=0, xattr_size=49, xattr_read=36, parsed_lines=36, memory_limit=4194304, node_limit=512, route_limit=256
- [x] Earlier profile attempts without counters preserved under `profile/`; gdb-run mount failures preserved under `profile-gdb/` as partial
- [x] Existing IPC files restored to `/dev/shm/caafs_context` and `/dev/shm/sem.caafs_sema`
- [x] No evaluation daemon or mount remained after cleanup
- [x] Final report: `docs/POLICY_INHERITANCE_CACHE_PERFORMANCE_RESULT_UBUNTU20.md`
- Decision: conditional merge recommendation because relative gains reproduced under both orders, while absolute values were collected under sustained external Firefox CPU load
- [x] Final artifact checksums recorded in `SHA256SUMS`
