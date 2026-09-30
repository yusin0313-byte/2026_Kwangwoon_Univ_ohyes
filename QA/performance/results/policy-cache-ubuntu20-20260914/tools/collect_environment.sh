#!/usr/bin/env bash
set -u

printf '# CAAFS policy cache performance environment\n\n'
printf 'Captured: %s\n' "$(date --iso-8601=seconds)"
printf 'Hostname: %s\n' "$(hostname)"
printf 'User: %s\n' "$(id)"

printf '\n## OS\n'
cat /etc/os-release
uname -a

printf '\n## CPU\n'
lscpu
governors="$({
    for governor_file in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
        [ -r "$governor_file" ] && cat "$governor_file"
    done
} | sort -u | paste -sd, -)"
printf 'Governors: %s\n' "${governors:-unavailable}"
printf 'Load average: '
cat /proc/loadavg
uptime

printf '\n## Memory\n'
free -h
grep -E '^(MemTotal|MemFree|MemAvailable|Buffers|Cached|SwapTotal|SwapFree):' /proc/meminfo

printf '\n## Backing filesystem and mounts\n'
findmnt -T /var/tmp/caafs-policy-cache-perf-WOr9OnjL
findmnt -T /tmp
df -Th /var/tmp/caafs-policy-cache-perf-WOr9OnjL /tmp
mount | grep -E ' type (fuse|fuse3|ext4) ' || true

printf '\n## FUSE and libfuse\n'
fusermount3 --version 2>&1 || fusermount --version 2>&1 || true
pkg-config --modversion fuse3 2>/dev/null || true
pkg-config --modversion fuse 2>/dev/null || true
dpkg-query -W 'fuse*' 'libfuse*' 2>/dev/null | awk 'NF >= 2' || true
ldconfig -p 2>/dev/null | grep -E 'libfuse|libpthread' || true

printf '\n## Compiler and runtimes\n'
gcc --version | head -n 1
python3 --version
ldd --version | head -n 1
getconf GNU_LIBC_VERSION 2>/dev/null || true
getconf GNU_LIBPTHREAD_VERSION 2>/dev/null || true
dpkg-query -W libc6 2>/dev/null || true

printf '\n## Repository\n'
git -C /var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo status --short --branch
git -C /var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo rev-parse HEAD
git -C /var/tmp/caafs-policy-cache-perf-WOr9OnjL/repo log -1 --format=fuller

printf '\n## Potential conflicts\n'
ps -eo pid,ppid,stat,etime,time,pcpu,pmem,comm,args --sort=pid | grep -E '[c]aafs|[c]ontext_aggrega|run_performance_eval' || true
ls -l /dev/shm/caafs_context /dev/shm/sem.caafs_sema 2>/dev/null || true
fuser -v /dev/shm/caafs_context /dev/shm/sem.caafs_sema 2>&1 || true
findmnt -t fuse,fuse3,fuse.caafs || true
