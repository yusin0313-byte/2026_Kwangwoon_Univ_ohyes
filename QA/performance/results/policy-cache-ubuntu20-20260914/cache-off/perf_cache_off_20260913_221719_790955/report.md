# Inheritance depth cache benchmark

Mode: cache-off; official repetitions per depth: 1000; excluded warmups per depth: 50.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-off | 1000 | 0 | 9.232 | 26.700 | 33.645 | 12.792 | 3.702 | 37.437 | 7.550 |
| 5 | cache-off | 1000 | 0 | 28.720 | 43.173 | 49.207 | 27.541 | 9.068 | 57.141 | 9.933 |
| 10 | cache-off | 1000 | 0 | 43.064 | 64.594 | 76.143 | 41.997 | 13.637 | 97.622 | 14.018 |
| 20 | cache-off | 1000 | 0 | 88.399 | 121.047 | 136.525 | 88.178 | 44.445 | 307.573 | 23.622 |
