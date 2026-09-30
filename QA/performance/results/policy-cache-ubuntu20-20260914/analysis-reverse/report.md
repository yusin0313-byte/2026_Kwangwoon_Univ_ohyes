# Paired policy cache benchmark summary

All values are recomputed from raw CSV. Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is the population standard deviation.

| 깊이 | 모드 | n | 실패 | 중앙값 | p95 | p99 | 평균 | 최소 | 최대 | 표준편차 |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-off | 1000 | 0 | 16.114 | 29.287 | 36.058 | 16.367 | 3.533 | 48.356 | 7.831 |
| 1 | cache-on | 1000 | 0 | 9.869 | 26.915 | 31.714 | 12.005 | 2.200 | 38.876 | 7.951 |
| 5 | cache-off | 1000 | 0 | 27.075 | 44.020 | 51.332 | 26.715 | 8.950 | 146.747 | 11.131 |
| 5 | cache-on | 1000 | 0 | 12.524 | 36.922 | 50.780 | 16.583 | 3.433 | 181.777 | 14.841 |
| 10 | cache-off | 1000 | 0 | 47.095 | 65.974 | 75.228 | 45.680 | 19.077 | 89.253 | 13.353 |
| 10 | cache-on | 1000 | 0 | 10.907 | 42.290 | 51.495 | 18.023 | 5.040 | 56.166 | 12.714 |
| 20 | cache-off | 1000 | 0 | 95.981 | 126.303 | 142.203 | 93.537 | 43.503 | 242.008 | 21.374 |
| 20 | cache-on | 1000 | 0 | 33.893 | 66.782 | 76.488 | 34.227 | 8.049 | 98.482 | 19.253 |

| 깊이 | 중앙값 변화율 | p95 변화율 | p99 변화율 | cache-off/cache-on 배수 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | -38.759% | -8.098% | -12.047% | 1.633x |
| 5 | -53.742% | -16.127% | -1.075% | 2.162x |
| 10 | -76.840% | -35.899% | -31.549% | 4.318x |
| 20 | -64.687% | -47.125% | -46.212% | 2.832x |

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
