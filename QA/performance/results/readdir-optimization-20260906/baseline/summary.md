# 통계 요약

모든 시간은 raw CSV의 `time.monotonic_ns()` 차이로 계산했습니다. 평균만 보지 말고 p95/p99를 함께 해석하세요.

## FUSE 성능 비교

| 환경 | 작업 | N | 평균 | 중앙값 | 최소 | p95 | p99 | 최대 | 중앙값 기준 오버헤드 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| fuse_no_policy | copy_1MiB | 100 | 82.744 ms | 89.947 ms | 17.387 ms | 106.921 ms | 116.131 ms | 117.616 ms | +7628.09% |
| fuse_no_policy | create_and_delete | 100 | 10.517 ms | 10.046 ms | 7.731 ms | 14.179 ms | 18.835 ms | 20.759 ms | +10570.15% |
| fuse_no_policy | read_1B | 100 | 5.971 ms | 5.433 ms | 3.903 ms | 9.771 ms | 11.570 ms | 13.503 ms | +8008.29% |
| fuse_no_policy | read_1MiB | 100 | 10.181 ms | 9.789 ms | 7.124 ms | 13.082 ms | 15.419 ms | 16.033 ms | +5482.74% |
| fuse_no_policy | read_4KiB | 100 | 6.035 ms | 5.702 ms | 3.449 ms | 8.274 ms | 11.379 ms | 12.035 ms | +8360.08% |
| fuse_no_policy | readdir_100_entries | 100 | 35.759 ms | 35.293 ms | 32.617 ms | 39.788 ms | 45.589 ms | 47.212 ms | +27365.44% |
| fuse_no_policy | rename | 100 | 32.429 ms | 31.632 ms | 25.978 ms | 38.188 ms | 46.257 ms | 49.783 ms | +12336.52% |
| fuse_no_policy | sequential_read_64MiB | 100 | 351.993 ms | 355.361 ms | 227.848 ms | 388.759 ms | 401.348 ms | 406.825 ms | +2715.77% |
| fuse_no_policy | stat | 100 | 3.782 ms | 3.375 ms | 2.791 ms | 5.987 ms | 8.251 ms | 8.292 ms | +9973.38% |
| fuse_policy | copy_1MiB | 100 | 101.311 ms | 102.490 ms | 22.481 ms | 122.410 ms | 270.017 ms | 308.228 ms | +8705.80% |
| fuse_policy | create_and_delete | 100 | 10.643 ms | 10.679 ms | 4.810 ms | 13.762 ms | 15.376 ms | 17.375 ms | +11242.09% |
| fuse_policy | read_1B | 100 | 1.590 ms | 1.240 ms | 1.177 ms | 5.745 ms | 6.562 ms | 9.239 ms | +1750.08% |
| fuse_policy | read_1MiB | 100 | 10.673 ms | 10.246 ms | 8.018 ms | 13.857 ms | 15.794 ms | 16.124 ms | +5742.98% |
| fuse_policy | read_4KiB | 100 | 6.327 ms | 6.183 ms | 4.469 ms | 7.860 ms | 9.269 ms | 10.102 ms | +9073.68% |
| fuse_policy | readdir_100_entries | 100 | 53.220 ms | 54.362 ms | 14.406 ms | 60.662 ms | 65.233 ms | 65.358 ms | +42205.76% |
| fuse_policy | rename | 100 | 30.349 ms | 32.546 ms | 6.597 ms | 42.499 ms | 83.052 ms | 90.238 ms | +12695.68% |
| fuse_policy | sequential_read_64MiB | 100 | 366.139 ms | 365.816 ms | 266.644 ms | 390.341 ms | 398.798 ms | 399.416 ms | +2798.62% |
| fuse_policy | stat | 100 | 4.234 ms | 3.945 ms | 3.300 ms | 5.995 ms | 7.660 ms | 8.307 ms | +11675.04% |
| plain | copy_1MiB | 100 | 1.424 ms | 1.164 ms | 1.011 ms | 2.445 ms | 3.733 ms | 4.749 ms | — |
| plain | create_and_delete | 100 | 0.118 ms | 0.094 ms | 0.093 ms | 0.202 ms | 0.755 ms | 0.857 ms | — |
| plain | read_1B | 100 | 0.164 ms | 0.067 ms | 0.066 ms | 0.180 ms | 2.382 ms | 5.061 ms | — |
| plain | read_1MiB | 100 | 0.221 ms | 0.175 ms | 0.156 ms | 0.602 ms | 1.201 ms | 1.501 ms | — |
| plain | read_4KiB | 100 | 0.081 ms | 0.067 ms | 0.066 ms | 0.154 ms | 0.365 ms | 0.406 ms | — |
| plain | readdir_100_entries | 100 | 0.172 ms | 0.128 ms | 0.127 ms | 0.223 ms | 0.831 ms | 2.227 ms | — |
| plain | rename | 100 | 0.326 ms | 0.254 ms | 0.249 ms | 0.740 ms | 1.490 ms | 1.497 ms | — |
| plain | sequential_read_64MiB | 100 | 13.035 ms | 12.620 ms | 10.487 ms | 15.915 ms | 20.103 ms | 20.558 ms | — |
| plain | stat | 100 | 0.041 ms | 0.034 ms | 0.033 ms | 0.036 ms | 0.230 ms | 0.415 ms | — |

## 정책 집행 지연

| 구간 | N | 평균 | 중앙값 | 최소 | p95 | p99 | 최대 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 공유 메모리 갱신 완료 → FUSE EACCES | 100 | 2.143 ms | 1.318 ms | 1.023 ms | 5.218 ms | 10.990 ms | 17.786 ms |

## 정책 확장성

| 축 | 수준 | N | 평균 | 중앙값 | p95 | p99 | 최대 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| directory_listing | 100 | 100 | 56726.5 µs | 56881.5 µs | 62176.8 µs | 65444.8 µs | 66902.2 µs |
| directory_listing | 1000 | 100 | 483987.5 µs | 484752.1 µs | 528453.1 µs | 556917.6 µs | 1159322.3 µs |
| directory_listing | 10000 | 100 | 4696507.6 µs | 4736834.1 µs | 5243891.9 µs | 5539469.2 µs | 6174522.1 µs |
| inheritance_depth_access | 1 | 100 | 10630.6 µs | 10297.7 µs | 13267.0 µs | 14718.4 µs | 15398.8 µs |
| inheritance_depth_access | 5 | 100 | 20521.8 µs | 20063.2 µs | 24835.7 µs | 29994.4 µs | 30264.4 µs |
| inheritance_depth_access | 10 | 100 | 35104.7 µs | 35270.0 µs | 40070.6 µs | 43844.7 µs | 44048.6 µs |
| inheritance_depth_access | 20 | 100 | 83259.8 µs | 82913.8 µs | 89513.0 µs | 95750.5 µs | 96856.3 µs |
| policy_count_access | 1 | 100 | 9806.1 µs | 9336.8 µs | 13916.0 µs | 15326.6 µs | 18536.8 µs |
| policy_count_access | 10 | 100 | 10732.0 µs | 10510.7 µs | 13508.4 µs | 14982.8 µs | 19461.9 µs |
| policy_count_access | 50 | 100 | 9282.1 µs | 9723.0 µs | 14000.3 µs | 15275.0 µs | 15348.3 µs |
| policy_count_access | 100 | 100 | 10604.0 µs | 10182.3 µs | 14411.0 µs | 15271.5 µs | 15798.4 µs |
