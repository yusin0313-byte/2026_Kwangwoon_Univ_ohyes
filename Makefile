CC := gcc

# [패키지 환경 설정] 
# 만약 libfuse3-dev를 설치하셨다면 아래 'fuse'를 'fuse3'로 변경하십시오.
PKG_MODULES := gio-2.0 fuse3

# [컴파일러 플래그] 
# pkg-config로 필요한 모든 헤더 경로(-I)와 매크로(-D)를 한 번에 가져옵니다.
CFLAGS := -Wall -g -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude $(shell pkg-config --cflags $(PKG_MODULES))

# [링커 플래그 분리]
LDFLAGS_CTX  := -lpthread -lncurses -lrt $(shell pkg-config --libs gio-2.0)
LDFLAGS_FUSE := -lpthread -lrt $(shell pkg-config --libs fuse3)

# [소스 및 오브젝트]
SRCS_CTX  := src/context_aggregator.c
SRCS_FUSE := src/fuse_passthrough.c src/policy_eval.c

OBJS_CTX  := $(SRCS_CTX:.c=.o)
OBJS_FUSE := $(SRCS_FUSE:.c=.o)

# [최종 빌드 타겟]
TARGET_CTX  := context_aggregator
TARGET_FUSE := caafs_daemon

# =====================================================================

.PHONY: all clean test test-c test-python

all: $(TARGET_CTX) $(TARGET_FUSE)

# 1. 문맥 수집기 빌드
$(TARGET_CTX): $(OBJS_CTX)
	$(CC) $(CFLAGS) -o $@ $(OBJS_CTX) $(LDFLAGS_CTX)

# 2. FUSE 마스터 데몬 빌드
$(TARGET_FUSE): $(OBJS_FUSE)
	$(CC) $(CFLAGS) -o $@ $(OBJS_FUSE) $(LDFLAGS_FUSE)

# 공통 오브젝트 생성 규칙
%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

# 빌드 찌꺼기 청소
clean:
	rm -f $(OBJS_CTX) $(OBJS_FUSE) $(TARGET_CTX) $(TARGET_FUSE)
	$(MAKE) -C tests/c clean

test-c:
	$(MAKE) -C tests/c test

test-python:
	python3 -m unittest discover -s tests -p 'test_*.py' -v

test: all test-c test-python
