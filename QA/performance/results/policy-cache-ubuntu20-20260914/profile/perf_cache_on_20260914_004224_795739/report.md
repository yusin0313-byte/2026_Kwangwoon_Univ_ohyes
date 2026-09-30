# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 15; excluded warmups per depth: 0.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 15 | 0 | 16.243 | 28.599 | 30.701 | 16.908 | 5.743 | 31.227 | 7.427 |
| 5 | cache-on | 15 | 0 | 25.129 | 34.751 | 36.238 | 21.908 | 4.896 | 36.610 | 9.576 |
| 10 | cache-on | 15 | 0 | 33.796 | 46.127 | 49.645 | 29.437 | 9.080 | 50.525 | 12.114 |
| 20 | cache-on | 15 | 0 | 43.723 | 57.695 | 61.757 | 43.737 | 24.787 | 62.773 | 9.244 |
