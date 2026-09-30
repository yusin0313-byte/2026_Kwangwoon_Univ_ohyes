# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 1000; excluded warmups per depth: 50.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 1000 | 0 | 9.869 | 26.915 | 31.714 | 12.005 | 2.200 | 38.876 | 7.951 |
| 5 | cache-on | 1000 | 0 | 12.524 | 36.922 | 50.780 | 16.583 | 3.433 | 181.777 | 14.841 |
| 10 | cache-on | 1000 | 0 | 10.907 | 42.290 | 51.495 | 18.023 | 5.040 | 56.166 | 12.714 |
| 20 | cache-on | 1000 | 0 | 33.893 | 66.782 | 76.488 | 34.227 | 8.049 | 98.482 | 19.253 |
