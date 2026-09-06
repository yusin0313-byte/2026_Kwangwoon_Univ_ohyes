# 통계 요약

모든 시간은 raw CSV의 `time.monotonic_ns()` 차이로 계산했습니다. 평균만 보지 말고 p95/p99를 함께 해석하세요.

## FUSE 성능 비교

| 환경 | 작업 | N | 평균 | 중앙값 | 최소 | p95 | p99 | 최대 | 중앙값 기준 오버헤드 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| fuse_no_policy | copy_1MiB | 100 | 75.423 ms | 73.952 ms | 53.399 ms | 90.912 ms | 96.180 ms | 107.460 ms | +6347.13% |
| fuse_no_policy | create_and_delete | 100 | 8.310 ms | 8.011 ms | 6.360 ms | 11.655 ms | 13.978 ms | 16.303 ms | +8376.92% |
| fuse_no_policy | read_1B | 100 | 5.006 ms | 4.638 ms | 3.766 ms | 7.432 ms | 9.877 ms | 11.049 ms | +6775.70% |
| fuse_no_policy | read_1MiB | 100 | 9.649 ms | 9.005 ms | 5.625 ms | 13.238 ms | 15.761 ms | 24.900 ms | +5621.33% |
| fuse_no_policy | read_4KiB | 100 | 5.296 ms | 4.719 ms | 3.541 ms | 7.900 ms | 10.144 ms | 11.425 ms | +6849.94% |
| fuse_no_policy | readdir_100_entries | 100 | 9.163 ms | 8.880 ms | 6.798 ms | 11.668 ms | 13.380 ms | 14.124 ms | +6720.33% |
| fuse_no_policy | rename | 100 | 25.644 ms | 24.741 ms | 20.244 ms | 30.657 ms | 42.644 ms | 46.464 ms | +9602.39% |
| fuse_no_policy | sequential_read_64MiB | 100 | 334.071 ms | 336.892 ms | 217.117 ms | 365.629 ms | 378.904 ms | 399.972 ms | +2546.23% |
| fuse_no_policy | stat | 100 | 3.127 ms | 2.891 ms | 2.297 ms | 4.593 ms | 5.500 ms | 6.185 ms | +8528.44% |
| fuse_policy | copy_1MiB | 100 | 81.586 ms | 79.743 ms | 71.432 ms | 93.142 ms | 117.382 ms | 118.013 ms | +6851.90% |
| fuse_policy | create_and_delete | 100 | 9.561 ms | 9.157 ms | 5.790 ms | 12.543 ms | 14.061 ms | 16.148 ms | +9590.31% |
| fuse_policy | read_1B | 100 | 5.121 ms | 4.711 ms | 3.540 ms | 7.368 ms | 8.811 ms | 16.073 ms | +6884.15% |
| fuse_policy | read_1MiB | 100 | 9.519 ms | 9.038 ms | 7.183 ms | 12.660 ms | 13.620 ms | 14.483 ms | +5642.24% |
| fuse_policy | read_4KiB | 100 | 5.244 ms | 4.805 ms | 3.954 ms | 7.971 ms | 8.584 ms | 10.900 ms | +6975.86% |
| fuse_policy | readdir_100_entries | 100 | 11.306 ms | 11.771 ms | 2.393 ms | 14.923 ms | 15.526 ms | 16.106 ms | +8940.42% |
| fuse_policy | rename | 100 | 28.633 ms | 27.389 ms | 21.716 ms | 36.108 ms | 38.326 ms | 47.107 ms | +10640.63% |
| fuse_policy | sequential_read_64MiB | 100 | 341.095 ms | 342.994 ms | 171.933 ms | 377.467 ms | 403.583 ms | 1311.269 ms | +2594.16% |
| fuse_policy | stat | 100 | 3.892 ms | 3.387 ms | 2.424 ms | 6.884 ms | 9.599 ms | 13.145 ms | +10009.80% |
| plain | copy_1MiB | 100 | 1.338 ms | 1.147 ms | 1.009 ms | 2.164 ms | 3.204 ms | 4.226 ms | — |
| plain | create_and_delete | 100 | 0.111 ms | 0.095 ms | 0.093 ms | 0.175 ms | 0.402 ms | 0.468 ms | — |
| plain | read_1B | 100 | 0.121 ms | 0.067 ms | 0.067 ms | 0.160 ms | 1.016 ms | 3.498 ms | — |
| plain | read_1MiB | 100 | 0.233 ms | 0.157 ms | 0.153 ms | 0.654 ms | 1.688 ms | 2.356 ms | — |
| plain | read_4KiB | 100 | 0.078 ms | 0.068 ms | 0.067 ms | 0.134 ms | 0.309 ms | 0.406 ms | — |
| plain | readdir_100_entries | 100 | 0.152 ms | 0.130 ms | 0.129 ms | 0.243 ms | 0.619 ms | 0.696 ms | — |
| plain | rename | 100 | 0.337 ms | 0.255 ms | 0.249 ms | 0.641 ms | 2.000 ms | 2.397 ms | — |
| plain | sequential_read_64MiB | 100 | 13.343 ms | 12.731 ms | 10.956 ms | 17.338 ms | 24.579 ms | 29.117 ms | — |
| plain | stat | 100 | 0.052 ms | 0.034 ms | 0.033 ms | 0.038 ms | 0.898 ms | 0.974 ms | — |

## 정책 집행 지연

| 구간 | N | 평균 | 중앙값 | 최소 | p95 | p99 | 최대 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 공유 메모리 갱신 완료 → FUSE EACCES | 100 | 1.476 ms | 1.022 ms | 0.742 ms | 3.337 ms | 4.140 ms | 4.437 ms |

## 정책 확장성

| 축 | 수준 | N | 평균 | 중앙값 | p95 | p99 | 최대 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| directory_listing | 100 | 100 | 11738.0 µs | 11193.4 µs | 14577.0 µs | 16193.8 µs | 32452.0 µs |
| directory_listing | 1000 | 100 | 61018.8 µs | 60347.9 µs | 67084.7 µs | 70995.2 µs | 80521.1 µs |
| directory_listing | 10000 | 100 | 540207.2 µs | 538044.9 µs | 595138.0 µs | 629118.3 µs | 645742.3 µs |
| inheritance_depth_access | 1 | 100 | 9227.0 µs | 8267.7 µs | 12346.8 µs | 25104.8 µs | 26131.3 µs |
| inheritance_depth_access | 5 | 100 | 15492.6 µs | 13729.1 µs | 18943.5 µs | 29698.0 µs | 116905.7 µs |
| inheritance_depth_access | 10 | 100 | 21239.2 µs | 21703.9 µs | 28571.0 µs | 31572.7 µs | 33162.8 µs |
| inheritance_depth_access | 20 | 100 | 43660.8 µs | 42737.1 µs | 49368.3 µs | 54921.0 µs | 67608.3 µs |
| policy_count_access | 1 | 100 | 9204.6 µs | 8851.4 µs | 12672.1 µs | 13679.1 µs | 18744.8 µs |
| policy_count_access | 10 | 100 | 9075.4 µs | 8688.9 µs | 12766.7 µs | 16597.0 µs | 23048.8 µs |
| policy_count_access | 50 | 100 | 7986.4 µs | 7553.5 µs | 10573.1 µs | 11936.5 µs | 17705.1 µs |
| policy_count_access | 100 | 100 | 8189.5 µs | 7738.4 µs | 12118.6 µs | 13335.6 µs | 16273.9 µs |
