# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 15; excluded warmups per depth: 0.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 15 | 0 | 15.492 | 28.423 | 30.305 | 16.199 | 4.259 | 30.776 | 7.112 |
| 5 | cache-on | 15 | 0 | 7.617 | 23.900 | 28.590 | 10.727 | 4.709 | 29.763 | 7.208 |
| 10 | cache-on | 15 | 0 | 8.616 | 11.777 | 12.016 | 9.263 | 5.885 | 12.075 | 1.727 |
| 20 | cache-on | 15 | 0 | 14.935 | 58.452 | 60.229 | 26.980 | 10.006 | 60.673 | 18.929 |
