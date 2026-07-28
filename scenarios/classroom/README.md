# 강의실 시나리오

## 목적

강의 시간, 사용자 역할, 시험 상태 등의 문맥에 따라
학생에게 제공되는 파일을 동적으로 제어하는 시나리오이다.

## 디렉토리

- common: 항상 공개되는 강의실 안내 자료
- lecture: 강의 시작 후 공개되는 강의자료
- assignment: 과제 공개 후 접근 가능한 자료
- professor: 교수자 전용 자료
- exam: 시험 시간에만 제공되는 자료

## 환경 구성

```bash
./scenarios/classroom/setup_classroom.sh
