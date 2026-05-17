CC:=gcc
CFLAGS := -Wall -I../include $(shell pkg-config --cflags gio-2.0)
LDFLAGS := $(shell pkg-config --libs gio-2.0)

SRCS := bt_detector.c

OBJS := $(SRCS:.c=.o)

TARGET := bt_detector wifi_detector

all: $(TARGET)

bt_detector: bt_detector.o
	$(CC) $(CFLAGS) -o $@ bt_detector.o $(LDFLAGS)

wifi_detector: wifi_detector.o
	$(CC) $(CFLAGS) -o $@ wifi_detector.o $(LDFLAGS)

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f *.o $(TARGET)