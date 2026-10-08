# Inheritance depth cache benchmark

Mode: cache-on; official repetitions per depth: 15; excluded warmups per depth: 0.

Percentiles use linear interpolation at `(n - 1) * p`; standard deviation is population standard deviation.

| depth | mode | n | failures | median ms | p95 ms | p99 ms | mean ms | min ms | max ms | stdev ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | cache-on | 15 | 0 | 6.969 | 11.191 | 13.150 | 7.399 | 4.731 | 13.640 | 2.266 |
| 5 | cache-on | 15 | 0 | 12.517 | 19.343 | 20.500 | 13.539 | 6.718 | 20.789 | 3.997 |
| 10 | cache-on | 15 | 0 | 6.118 | 8.551 | 9.138 | 6.439 | 4.668 | 9.285 | 1.212 |
| 20 | cache-on | 15 | 0 | 33.209 | 47.271 | 48.267 | 34.412 | 15.149 | 48.516 | 8.439 |
