# Inheritance depth cache benchmark

Mode: cache-off; official repetitions per depth: 3; excluded warmups per depth: 2.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-off | 3 | 0 | 18.412 | 23.833 | 24.315 | 17.681 | 10.196 | 24.435 | 5.836 |
| 5 | cache-off | 3 | 0 | 26.516 | 28.538 | 28.717 | 26.814 | 25.164 | 28.762 | 1.484 |
| 10 | cache-off | 3 | 0 | 44.693 | 46.569 | 46.736 | 43.996 | 40.517 | 46.778 | 2.603 |
| 20 | cache-off | 3 | 0 | 94.089 | 100.625 | 101.206 | 94.383 | 87.707 | 101.351 | 5.574 |
