# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 15; excluded warmups per depth: 0.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 15 | 0 | 3.376 | 8.684 | 16.817 | 4.371 | 2.688 | 18.850 | 3.895 |
| 5 | cache-on | 15 | 0 | 10.480 | 19.687 | 19.810 | 11.555 | 4.429 | 19.841 | 5.118 |
| 10 | cache-on | 15 | 0 | 28.318 | 41.679 | 47.602 | 26.590 | 14.472 | 49.083 | 8.831 |
| 20 | cache-on | 15 | 0 | 26.707 | 44.659 | 49.140 | 28.714 | 12.211 | 50.261 | 9.636 |
