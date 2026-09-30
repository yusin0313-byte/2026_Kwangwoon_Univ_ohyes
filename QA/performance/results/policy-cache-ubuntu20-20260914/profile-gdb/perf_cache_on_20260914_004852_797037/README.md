# CAAFS 성능 평가 결과

이 폴더 하나가 실행 결과의 완결된 묶음입니다. 먼저 **report.md**를 읽으세요.

| 파일 | 내용 |
| --- | --- |
| report.md | 결과 요약, 지표 정의, 미측정 항목과 해석 주의사항 |
| summary.md | 평균·중앙값·최소·최대·p95·p99와 FUSE 오버헤드 표 |
| summary.csv | summary.md와 같은 수치의 기계 판독용 CSV |
| environment.txt | 하드웨어·커널·마운트·실행 옵션 |
| raw/filesystem_operations.csv | 파일시스템 작업별 원시 monotonic timestamp |
| raw/context_to_block.csv | 공유 메모리 갱신→FUSE EACCES 원시 monotonic timestamp |
| raw/scalability.csv | 정책 수·상속 깊이·파일 수 확장성 원시값 |
| charts/*.svg | 확장성 그래프(SVG) |
| execution.log | 실행 중 진단 로그와 FUSE daemon 로그 |

## 측정 단위와 기준

- 시간 원본은 Python `time.monotonic_ns()`이며 단위는 ns이다.
- 보고서의 지연시간 단위는 ms, 정책 판정처럼 짧은 항목은 µs도 병기한다.
- 기본 실행은 모든 지점 **100회**다. `--quick` 결과는 사전 점검용이며 공식 성능 수치로 사용하면 안 된다.
- 일반 파일시스템은 FUSE backing directory를 직접 접근한다. FUSE 두 모드는 같은 파일과 같은 마운트를 사용한다.
- `FUSE 정책` 모드는 현재 문맥에 **일치하지 않는 정책**을 붙인다. 따라서 접근은 허용되지만 정책 xattr 파싱·판정·부모 탐색 비용은 포함한다.

## 해석에서 반드시 구분할 것

`공유 메모리 갱신 → FUSE EACCES`는 보안 집행 지연이다. Nautilus 목록 변화는 포함하지 않는다.
UI 새로고침은 별도 측정 대상이며, 현재 저장소에는 화면 변화의 monotonic timestamp를 찍는 자동 probe가 없으므로 이 실행에서는 의도적으로 `미측정`으로 기록된다.
