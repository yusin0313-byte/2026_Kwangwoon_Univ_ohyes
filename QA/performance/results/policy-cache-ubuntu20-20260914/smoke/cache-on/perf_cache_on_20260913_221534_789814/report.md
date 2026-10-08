# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 3; excluded warmups per depth: 2.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 3 | 0 | 3.697 | 10.723 | 11.347 | 6.197 | 3.392 | 11.504 | 3.754 |
| 5 | cache-on | 3 | 0 | 13.318 | 16.807 | 17.117 | 13.116 | 8.835 | 17.195 | 3.416 |
| 10 | cache-on | 3 | 0 | 11.025 | 27.562 | 29.031 | 15.659 | 6.554 | 29.399 | 9.885 |
| 20 | cache-on | 3 | 0 | 11.782 | 12.795 | 12.885 | 12.060 | 11.491 | 12.908 | 0.611 |
