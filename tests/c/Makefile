CC ?= gcc
PKG_CFLAGS := $(shell pkg-config --cflags gio-2.0)
FUSE_PKG_CFLAGS := $(shell pkg-config --cflags gio-2.0 fuse3)
FUSE_PKG_LIBS := $(shell pkg-config --libs gio-2.0 fuse3)
CFLAGS ?= -Wall -Wextra -Werror -std=gnu11 -g
CFLAGS += -I../../include $(PKG_CFLAGS)

TARGETS := test_fuse_policy test_fuse_integration test_policy_edge test_detectors

.PHONY: all test clean

all: $(TARGETS)

test_fuse_policy: test_fuse_policy.c ../../src/policy_eval.c
	$(CC) $(CFLAGS) -o $@ test_fuse_policy.c ../../src/policy_eval.c

test_fuse_integration: test_fuse_integration.c ../../src/fuse_passthrough.c ../../src/policy_eval.c
	$(CC) $(CFLAGS) -Wno-unused-parameter $(FUSE_PKG_CFLAGS) \
		-o $@ test_fuse_integration.c ../../src/policy_eval.c \
		$(FUSE_PKG_LIBS) -lpthread -lrt

# 경계값·실패 모드 검사. 데몬 구현을 끌어오므로 통합 테스트와 같은 플래그를 쓴다.
test_policy_edge: test_policy_edge.c ../../src/fuse_passthrough.c ../../src/policy_eval.c
	$(CC) $(CFLAGS) -Wno-unused-parameter $(FUSE_PKG_CFLAGS) \
		-o $@ test_policy_edge.c ../../src/policy_eval.c \
		$(FUSE_PKG_LIBS) -lpthread -lrt

test_detectors: test_detectors.c
	$(CC) $(CFLAGS) -o $@ test_detectors.c

test: all
	./test_fuse_policy
	./test_fuse_integration
	./test_policy_edge
	./test_detectors

clean:
	rm -f $(TARGETS)
