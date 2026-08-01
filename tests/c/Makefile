CC ?= gcc
PKG_CFLAGS := $(shell pkg-config --cflags gio-2.0)
CFLAGS ?= -Wall -Wextra -Werror -std=gnu11 -g
CFLAGS += -I../../include $(PKG_CFLAGS)

TARGETS := test_fuse_policy test_detectors

.PHONY: all test clean

all: $(TARGETS)

test_fuse_policy: test_fuse_policy.c ../../src/policy_eval.c
	$(CC) $(CFLAGS) -o $@ test_fuse_policy.c ../../src/policy_eval.c

test_detectors: test_detectors.c
	$(CC) $(CFLAGS) -o $@ test_detectors.c

test: all
	./test_fuse_policy
	./test_detectors

clean:
	rm -f $(TARGETS)
