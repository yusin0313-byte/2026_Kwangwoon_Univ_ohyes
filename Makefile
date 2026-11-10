CC := gcc

# [패키지 환경 설정] 
# 만약 libfuse3-dev를 설치하셨다면 아래 'fuse'를 'fuse3'로 변경하십시오.
PKG_MODULES := gio-2.0 fuse3

# [컴파일러 플래그] 
# pkg-config로 필요한 모든 헤더 경로(-I)와 매크로(-D)를 한 번에 가져옵니다.
CFLAGS := -Wall -g -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude $(shell pkg-config --cflags $(PKG_MODULES))

# [링커 플래그 분리]
# 수집기 TUI 는 ncursesw(와이드 문자판) — 한글 이름·SSID 표시용
LDFLAGS_CTX  := -lpthread -lncursesw -lrt $(shell pkg-config --libs gio-2.0)
LDFLAGS_FUSE := -lpthread -lrt $(shell pkg-config --libs fuse3)

# [소스 및 오브젝트]
SRCS_CTX  := src/context_aggregator.c src/tail_latency_trace.c
SRCS_FUSE := src/fuse_passthrough.c src/policy_eval.c src/tail_latency_trace.c src/room_match.c

OBJS_CTX  := $(SRCS_CTX:.c=.o)
OBJS_FUSE := $(SRCS_FUSE:.c=.o)

# [최종 빌드 타겟]
TARGET_CTX  := context_aggregator
TARGET_FUSE := caafs_daemon

# =====================================================================

.PHONY: all clean test test-c test-python qa qa-e2e qa-list qa-manual qa-autorun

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

# =====================================================================
# QA — 실제로 FUSE 를 마운트해 정책 동작까지 확인한다.
# 단위 테스트(test)와 달리 caafs_daemon 을 띄우므로 시간이 더 걸린다.
# 자세한 내용은 QA/README.md
# =====================================================================

# 빌드 + 단위 테스트 + e2e 시나리오. 결과는 QA/.last_report.md 에도 남는다.
#
# 실패하면 make 가 "Error 1" 을 찍는데, 이는 make 가 고장난 게 아니라
# QA 에 FAIL 이 있다는 뜻이다. 오해하지 않도록 그 직전에 한 줄 남긴다.
qa:
	@bash QA/run_qa.sh || { \
	  printf '\n  ※ QA 에 FAIL 이 있습니다. 상세는 QA/.last_report.md\n'; \
	  printf '     아래 "Error 1" 은 make 가 그 결과를 전달한 것뿐입니다.\n\n'; \
	  exit 1; }

# e2e 시나리오만 (빌드·단위 테스트 생략)
qa-e2e:
	@bash QA/run_qa.sh e2e || { \
	  printf '\n  ※ e2e 에 FAIL 이 있습니다. 상세는 QA/.last_report.md\n'; \
	  printf '     아래 "Error 1" 은 make 가 그 결과를 전달한 것뿐입니다.\n\n'; \
	  exit 1; }

# 테스트 대상 커버리지 요약
qa-list:
	bash QA/run_qa.sh --list

# 수동 QA 진행 도우미. 자동으로 되는 건 스크립트가 하고 사람은 판정만 한다.
# 대화형이라 반드시 사람이 직접 실행해야 한다.  결과는 QA/.last_manual_report.md
qa-manual:
	bash QA/manual_qa.sh


# auto_run/auto_close 실측 (X11 필요). 다른 QA 와 달리 GUI 앱을 띄운다.
qa-autorun:
	bash QA/autorun/run.sh
