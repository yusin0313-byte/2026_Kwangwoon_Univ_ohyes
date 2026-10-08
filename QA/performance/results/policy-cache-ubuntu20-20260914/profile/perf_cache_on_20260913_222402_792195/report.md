# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 15; excluded warmups per depth: 0.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 15 | 0 | 13.031 | 27.633 | 28.472 | 14.600 | 3.286 | 28.682 | 8.472 |
| 5 | cache-on | 15 | 0 | 5.792 | 8.795 | 9.602 | 6.227 | 4.398 | 9.803 | 1.478 |
| 10 | cache-on | 15 | 0 | 6.780 | 10.486 | 12.326 | 7.480 | 4.812 | 12.786 | 2.035 |
| 20 | cache-on | 15 | 0 | 13.798 | 18.469 | 20.550 | 14.278 | 9.920 | 21.070 | 2.762 |
