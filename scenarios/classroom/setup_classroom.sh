#!/bin/bash

SOURCE_DIR="$(cd "$(dirname "$0")" && pwd)/files"
TARGET_DIR="/tmp/fuse_root/classroom"

echo "[강의실 시나리오 환경 구성 시작]"

if [ ! -d "$SOURCE_DIR" ]; then
    echo "오류: 원본 파일 디렉토리가 없습니다."
    echo "$SOURCE_DIR"
    exit 1
fi

mkdir -p /tmp/fuse_root

if [ -d "$TARGET_DIR" ]; then
    echo "기존 강의실 테스트 환경을 삭제합니다."
    rm -rf "$TARGET_DIR"
fi

mkdir -p "$TARGET_DIR"
cp -r "$SOURCE_DIR"/. "$TARGET_DIR"/

echo "강의실 테스트 환경 생성 완료"
echo "생성 위치: $TARGET_DIR"

find "$TARGET_DIR" -type f
