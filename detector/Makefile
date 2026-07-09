CC:=gcc
CFLAGS := -Wall -I../include $(shell pkg-config --cflags gio-2.0)
LDFLAGS := -lncurses $(shell pkg-config --libs gio-2.0)

SRCS := bt_detector_dbus.c

OBJS := $(SRCS:.c=.o)

TARGET := bt_detector_dbus wifi_detector process_detector

all: $(TARGET)

bt_detector_dbus: bt_detector_dbus.o
	$(CC) $(CFLAGS) -o $@ bt_detector_dbus.o $(LDFLAGS)

wifi_detector: wifi_detector.o
	$(CC) $(CFLAGS) -o $@ wifi_detector.o $(LDFLAGS)

process_detector: process_detector.o
	$(CC) $(CFLAGS) -o $@ process_detector.o $(LDFLAGS)

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f *.o $(TARGET)
