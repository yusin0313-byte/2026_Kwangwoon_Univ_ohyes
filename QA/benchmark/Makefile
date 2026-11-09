# CAAFS 벤치마크 C 측정기 빌드 — make -C QA/benchmark
#
# 판정 측정기는 데몬과 같은 src/policy_eval.c·src/room_match.c 를 링크한다.
# 데몬과 같은 최적화 수준(-O0, 루트 Makefile 은 -O 옵션이 없다)으로 빌드해야
# 데몬 안에서의 판정 비용과 비교할 수 있다.
# 헤더 의존성을 적어 두었다 — 헤더를 바꾸면 다시 빌드된다(루트 Makefile 과 다르다).

CC ?= gcc
ROOT := ../..
GIO_CFLAGS := $(shell pkg-config --cflags gio-2.0)
# 순수 FUSE 기준선 데몬(pure_fuse)은 데몬과 같은 libfuse3 를 쓴다
FUSE_CFLAGS := $(shell pkg-config --cflags fuse3)
FUSE_LIBS := $(shell pkg-config --libs fuse3)
CFLAGS := -Wall -Wextra -g -std=gnu11 -I$(ROOT)/include
HEADERS := $(ROOT)/include/caafs_struct.h $(ROOT)/include/policy_eval.h \
           $(ROOT)/include/room_match.h $(ROOT)/include/caafs_socket.h

BINS := bin/syscall_bench bin/policy_eval_bench bin/pipeline_probe bin/pure_fuse

.PHONY: all clean
all: $(BINS)

bin:
	mkdir -p bin

bin/syscall_bench: syscall_bench.c | bin
	$(CC) $(CFLAGS) -o $@ $<

bin/policy_eval_bench: policy_eval_bench.c $(ROOT)/src/policy_eval.c $(ROOT)/src/room_match.c $(HEADERS) | bin
	$(CC) $(CFLAGS) $(GIO_CFLAGS) -o $@ policy_eval_bench.c $(ROOT)/src/policy_eval.c $(ROOT)/src/room_match.c -lm

bin/pipeline_probe: pipeline_probe.c $(HEADERS) | bin
	$(CC) $(CFLAGS) $(GIO_CFLAGS) -o $@ $< -lrt

# 최적화 수준은 데몬과 같게(-O 없음) — 기준선이 더 빠르게 컴파일되면 차이가 부풀려진다
bin/pure_fuse: pure_fuse.c | bin
	$(CC) $(CFLAGS) $(FUSE_CFLAGS) -o $@ $< $(FUSE_LIBS)

clean:
	rm -rf bin
