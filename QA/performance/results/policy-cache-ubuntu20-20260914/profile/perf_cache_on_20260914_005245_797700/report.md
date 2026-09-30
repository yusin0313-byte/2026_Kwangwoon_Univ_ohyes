# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 15; excluded warmups per depth: 0.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 15 | 0 | 5.669 | 25.308 | 29.680 | 9.839 | 2.435 | 30.772 | 7.962 |
| 5 | cache-on | 15 | 0 | 19.951 | 27.919 | 28.133 | 18.928 | 5.789 | 28.187 | 7.222 |
| 10 | cache-on | 15 | 0 | 36.099 | 46.730 | 47.352 | 34.479 | 8.146 | 47.507 | 9.862 |
| 20 | cache-on | 15 | 0 | 48.393 | 76.942 | 79.584 | 50.897 | 26.811 | 80.244 | 17.525 |
