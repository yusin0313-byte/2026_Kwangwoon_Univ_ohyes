# CAAFS 속도 평가 보고서

**판정:** 공식 반복 횟수 충족(각 지점 100회 이상)

## 먼저 읽을 결론

- **공유 메모리 갱신 → 접근 차단(EACCES)**: 평균 2.143 ms, 중앙값 1.318 ms, p95 5.218 ms, p99 10.990 ms, 최대 17.786 ms.
- FUSE 성능 비교와 중앙값 기준 오버헤드는 `summary.md`의 **FUSE 성능 비교** 표를 보세요.
- 확장성 그래프는 `charts/`에 있습니다. 선형 증가 여부는 p95 선의 기울기로 판단하세요.

## 실제로 측정한 구간

| 지표 | 시작 | 종료 | 상태 |
| --- | --- | --- | --- |
| 정책 집행 지연 | 성능 스크립트가 공유 메모리에 문맥을 기록 완료 | FUSE `open()`이 최초 `EACCES` 반환 | 측정됨 |
| FUSE 오버헤드 | 각 파일시스템 호출 직전 | 호출 완료 | 측정됨 |
| 정책 확장성 | 각 `open/read` 또는 `readdir` 직전 | 호출 완료 | 측정됨 |

## 이번 실행에서 의도적으로 측정하지 않은 구간

| 지표 | 미측정 이유 | 필요한 추가 계측 |
| --- | --- | --- |
| 감지 지연(USB/프로세스 → detector 이벤트) | 실제 detector의 이벤트 생성 시점 monotonic 로그가 없음 | detector에서 환경 이벤트 수신·DGRAM 생성 시각을 구조화 CSV로 기록 |
| 문맥 반영 지연(detector 이벤트 → 공유 메모리) | aggregator가 입력 DGRAM과 공유 메모리 쓰기 시각을 함께 기록하지 않음 | aggregator에 event_id와 두 monotonic timestamp 기록 |
| UI 반영 지연(문맥 → Nautilus 목록) | Nautilus 화면 행 변화 probe가 없음 | AT-SPI 또는 Nautilus 확장에 화면 변화 timestamp 추가 |
| Auto-run / Auto-close | external_app의 조건 일치와 실제 창 표시·종료 timestamp가 없음 | external_app·AT-SPI/wmctrl probe에 event_id별 monotonic 로그 추가 |

따라서 이 파일의 **정책 집행 지연**을 UI 반영 지연과 합산하면 안 됩니다. 보안 차단은 먼저 완료될 수 있고 Nautilus 갱신은 refresh rate·캐시 때문에 더 늦을 수 있습니다.

## FUSE 비교 조건

1. `plain`: FUSE backing directory 직접 접근
2. `fuse_no_policy`: 같은 파일을 FUSE mount에서 접근, `user.cafs.policy` 없음
3. `fuse_policy`: 같은 파일을 FUSE mount에서 접근, 현재 문맥에 일치하지 않는 정책 존재

오버헤드(%) = `(CAAFS 중앙값 - 일반 파일시스템 중앙값) / 일반 파일시스템 중앙값 × 100` 입니다. 평균보다 꼬리 지연이 중요하면 p95/p99 열도 같이 비교하세요.

## 파일별 역할

- `environment.txt`: 수치 재현에 필요한 실행 환경
- `summary.md`, `summary.csv`: 통계 요약
- `raw/*.csv`: 검증·재분석 가능한 원본 monotonic timestamp
- `charts/*.svg`: 확장성 p95 그래프
- `execution.log`: daemon 기동·마운트·오류 진단 로그
