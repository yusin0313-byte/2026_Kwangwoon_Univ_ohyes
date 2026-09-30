# Inheritance depth cache benchmark

Mode: cache-off; official repetitions per depth: 1000; excluded warmups per depth: 50.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-off | 1000 | 0 | 16.114 | 29.287 | 36.058 | 16.367 | 3.533 | 48.356 | 7.831 |
| 5 | cache-off | 1000 | 0 | 27.075 | 44.020 | 51.332 | 26.715 | 8.950 | 146.747 | 11.131 |
| 10 | cache-off | 1000 | 0 | 47.095 | 65.974 | 75.228 | 45.680 | 19.077 | 89.253 | 13.353 |
| 20 | cache-off | 1000 | 0 | 95.981 | 126.303 | 142.203 | 93.537 | 43.503 | 242.008 | 21.374 |
