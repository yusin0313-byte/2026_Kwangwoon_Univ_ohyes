# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 1000; excluded warmups per depth: 50.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 1000 | 0 | 7.928 | 26.145 | 30.637 | 10.997 | 2.296 | 37.221 | 7.890 |
| 5 | cache-on | 1000 | 0 | 16.232 | 34.672 | 40.859 | 17.215 | 3.455 | 125.508 | 10.682 |
| 10 | cache-on | 1000 | 0 | 22.816 | 44.803 | 51.679 | 23.029 | 4.889 | 64.542 | 12.604 |
| 20 | cache-on | 1000 | 0 | 38.530 | 66.181 | 79.033 | 37.065 | 7.960 | 100.194 | 18.131 |
