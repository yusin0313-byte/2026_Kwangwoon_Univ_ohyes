CC ?= gcc
PKG_CFLAGS := $(shell pkg-config --cflags gio-2.0)
FUSE_PKG_CFLAGS := $(shell pkg-config --cflags gio-2.0 fuse3)
FUSE_PKG_LIBS := $(shell pkg-config --libs gio-2.0 fuse3)
CFLAGS ?= -Wall -Wextra -Werror -std=gnu11 -g
CFLAGS += -I../../include $(PKG_CFLAGS)

TARGETS := test_fuse_policy test_fuse_integration test_policy_edge test_detectors test_tail_latency_trace test_room_match

.PHONY: all test clean

all: $(TARGETS)

# policy_eval.c 는 방 조건 계산(room_match.c)을 쓴다 — 함께 링크한다
test_fuse_policy: test_fuse_policy.c ../../src/policy_eval.c ../../src/room_match.c
	$(CC) $(CFLAGS) -o $@ test_fuse_policy.c ../../src/policy_eval.c ../../src/room_match.c

# 데몬 구현(fuse_passthrough.c)을 통째로 include 하는 검사들.
# -D_GNU_SOURCE 가 필요하다 — 테스트 파일이 시스템 헤더를 먼저 include 하므로
# fuse_passthrough.c 상단의 #define _GNU_SOURCE 는 이미 늦다(헤더 가드에 걸린다).
# 빼면 copy_file_range(2) 가 암시적 선언이 되고 -Werror 에 걸려 빌드가 멈춘다.
test_fuse_integration: test_fuse_integration.c ../../src/fuse_passthrough.c ../../src/policy_eval.c ../../src/tail_latency_trace.c ../../src/room_match.c
	$(CC) $(CFLAGS) -Wno-unused-parameter -D_GNU_SOURCE $(FUSE_PKG_CFLAGS) \
		-o $@ test_fuse_integration.c ../../src/policy_eval.c ../../src/tail_latency_trace.c ../../src/room_match.c \
		$(FUSE_PKG_LIBS) -lpthread -lrt

# 경계값·실패 모드 검사. 데몬 구현을 끌어오므로 통합 테스트와 같은 플래그를 쓴다.
test_policy_edge: test_policy_edge.c ../../src/fuse_passthrough.c ../../src/policy_eval.c ../../src/tail_latency_trace.c ../../src/room_match.c
	$(CC) $(CFLAGS) -Wno-unused-parameter -D_GNU_SOURCE $(FUSE_PKG_CFLAGS) \
		-o $@ test_policy_edge.c ../../src/policy_eval.c ../../src/tail_latency_trace.c ../../src/room_match.c \
		$(FUSE_PKG_LIBS) -lpthread -lrt

test_detectors: test_detectors.c
	$(CC) $(CFLAGS) -o $@ test_detectors.c

test_tail_latency_trace: test_tail_latency_trace.c ../../src/tail_latency_trace.c
	$(CC) $(CFLAGS) -o $@ test_tail_latency_trace.c ../../src/tail_latency_trace.c -lrt

# 방 조건 계산(순수 함수) — 동글 없이 거리·중앙값·3상태를 검증한다
test_room_match: test_room_match.c ../../src/room_match.c
	$(CC) $(CFLAGS) -o $@ test_room_match.c ../../src/room_match.c

test: all
	./test_fuse_policy
	./test_fuse_integration
	./test_policy_edge
	./test_detectors
	./test_tail_latency_trace disabled
	./test_tail_latency_trace enabled
	./test_room_match

clean:
	rm -f $(TARGETS)
