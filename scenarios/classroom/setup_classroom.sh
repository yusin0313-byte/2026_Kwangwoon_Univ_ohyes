#!/bin/bash

set -e

ROOT_DIR="${CAAFS_ROOT_DIR:-/tmp/fuse_root}"
CLASSROOM_DIR="$ROOT_DIR/classroom"

echo "[Classroom Scenario] 기존 강의실 자료를 초기화합니다."

rm -rf "$CLASSROOM_DIR"

echo "[Classroom Scenario] 과목별 폴더를 생성합니다."

mkdir -p "$CLASSROOM_DIR/operating_system"
mkdir -p "$CLASSROOM_DIR/computer_network"

echo "[Classroom Scenario] 운영체제 강의자료를 생성합니다."

cat > "$CLASSROOM_DIR/operating_system/week01_lecture.pdf" <<'EOF'
운영체제 1주차 강의자료

주제:
- 운영체제의 역할
- 커널과 사용자 영역
- 프로세스의 기본 개념
EOF

cat > "$CLASSROOM_DIR/operating_system/week01_slide.pptx" <<'EOF'
운영체제 1주차 발표자료

1. 운영체제란 무엇인가
2. 프로세스와 프로그램
3. 시스템 콜
EOF

cat > "$CLASSROOM_DIR/operating_system/process_example.c" <<'EOF'
#include <stdio.h>
#include <unistd.h>

int main(void)
{
    printf("Operating System Process Example\n");
    printf("PID: %d\n", getpid());

    return 0;
}
EOF

echo "[Classroom Scenario] 컴퓨터네트워크 강의자료를 생성합니다."

cat > "$CLASSROOM_DIR/computer_network/week01_lecture.pdf" <<'EOF'
컴퓨터네트워크 1주차 강의자료

주제:
- 컴퓨터네트워크의 기본 구조
- OSI 7계층
- TCP/IP 모델
EOF

cat > "$CLASSROOM_DIR/computer_network/lab_guide.txt" <<'EOF'
컴퓨터네트워크 실습 안내

1. 현재 네트워크 인터페이스를 확인한다.
2. 게이트웨이 주소를 확인한다.
3. 패킷 캡처 결과를 확인한다.
EOF

cat > "$CLASSROOM_DIR/computer_network/packet_example.pcap" <<'EOF'
컴퓨터네트워크 패킷 예제 더미 파일

실제 시나리오에서는 Wireshark로 생성한 pcap 파일로 교체한다.
EOF

echo
echo "[Classroom Scenario] 생성 완료"
echo "경로: $CLASSROOM_DIR"
echo

find "$CLASSROOM_DIR" -type f | sort
