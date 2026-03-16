CC:=gcc
CFLAGS := -Wall -Iinclude

SRCS := src/context_monitor.c \
		src/cJSON.c \
		src/bluetooth_detector.c

OBJS := $(SRCS:.c=.o)

TARGET := context_monitor

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(TARGET) ./example/sock_test ./example/sock_test.o