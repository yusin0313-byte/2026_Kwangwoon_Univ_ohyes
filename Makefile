CC:=gcc
CFLAGS := -Wall -Iinclude
LDFLAGS1 = -L/usr/lib/x86_64-linux-gnu -lpthread -lrt


#fuse 용 플래그들
LDFLAGS2 = -L/usr/lib/x86_64-linux-gnu -lfuse3 -lpthread -lrt
MYFUSE= `pkg-config fuse3 --cflags --libs`

SRCS := src/context_monitor.c \
		src/cJSON.c \

SRCS_FUSE := src/fuse_passthrough.c

OBJS := $(SRCS:.c=.o)
OBJS_FUSE := $(SRCS_FUSE:.c=.o)

TARGET := context_monitor
TARGET_FUSE := fuse_caafs

all: $(TARGET) $(TARGET_FUSE)

$(TARGET): $(OBJS)
	$(CC) -fsanitize=address -g $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS1)

$(TARGET_FUSE): $(OBJS_FUSE)
	$(CC) $(CFLAGS) $(MYFUSE) -o $@ $(OBJS_FUSE) $(LDFLAGS2)

src/fuse_passthrough.o: src/fuse_passthrough.c
	$(CC) $(CFLAGS) $(MYFUSE) -c -o $@ $<

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(OBJS_FUSE) $(TARGET) $(TARGET_FUSE) fuse_caafs ./example/sock_test ./example/sock_test.o