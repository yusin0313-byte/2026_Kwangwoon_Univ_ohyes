# Paired policy cache benchmark summary

All values are recomputed from raw CSV. Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is the population standard deviation.

| 깊이 | 모드 | n | 실패 | 중앙값 | p95 | p99 | 평균 | 최소 | 최대 | 표준편차 |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-off | 1000 | 0 | 9.232 | 26.700 | 33.645 | 12.792 | 3.702 | 37.437 | 7.550 |
| 1 | cache-on | 1000 | 0 | 7.928 | 26.145 | 30.637 | 10.997 | 2.296 | 37.221 | 7.890 |
| 5 | cache-off | 1000 | 0 | 28.720 | 43.173 | 49.207 | 27.541 | 9.068 | 57.141 | 9.933 |
| 5 | cache-on | 1000 | 0 | 16.232 | 34.672 | 40.859 | 17.215 | 3.455 | 125.508 | 10.682 |
| 10 | cache-off | 1000 | 0 | 43.064 | 64.594 | 76.143 | 41.997 | 13.637 | 97.622 | 14.018 |
| 10 | cache-on | 1000 | 0 | 22.816 | 44.803 | 51.679 | 23.029 | 4.889 | 64.542 | 12.604 |
| 20 | cache-off | 1000 | 0 | 88.399 | 121.047 | 136.525 | 88.178 | 44.445 | 307.573 | 23.622 |
| 20 | cache-on | 1000 | 0 | 38.530 | 66.181 | 79.033 | 37.065 | 7.960 | 100.194 | 18.131 |

| 깊이 | 중앙값 변화율 | p95 변화율 | p99 변화율 | cache-off/cache-on 배수 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | -14.125% | -2.080% | -8.940% | 1.164x |
| 5 | -43.480% | -19.689% | -16.966% | 1.769x |
| 10 | -47.019% | -30.640% | -32.129% | 1.887x |
| 20 | -56.414% | -45.326% | -42.111% | 2.294x |

## 기존 공식 100회 결과(보조 비교)

| 깊이 | 기존 중앙값 | 기존 p95 | 기존 p99 |
| ---: | ---: | ---: | ---: |
| 1 | 8.268 ms | 12.347 ms | 25.105 ms |
| 5 | 13.729 ms | 18.944 ms | 29.698 ms |
| 10 | 21.704 ms | 28.571 ms | 31.573 ms |
| 20 | 42.737 ms | 49.368 ms | 54.921 ms |

The earlier 100-sample figures are auxiliary only; hardware, OS, load, and sample-count differences prevent direct attribution.

## Profile counters

- node_hits: 6422
- node_misses: 49
- route_hits: 979
- route_misses: 49
- invalidations: 0
- evictions: 0
- xattr_size: 49
- xattr_read: 36
- parsed_lines: 36
- memory_limit: 4194304
- node_limit: 512
- route_limit: 256

Validation status: PASS
