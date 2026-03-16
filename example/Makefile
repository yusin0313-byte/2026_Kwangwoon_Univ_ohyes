CC:=gcc
CFLAGS := -Wall -I../include

SRCS := sock_test.c \
		bt_detector.c \
		../src/cJSON.c

OBJS := sock_test.o

TARGET := sock_test

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(TARGET)