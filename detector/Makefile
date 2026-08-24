CC:=gcc
CFLAGS := -Wall -I../include $(shell pkg-config --cflags gio-2.0 libudev)
LDFLAGS := -lncurses $(shell pkg-config --libs gio-2.0)
LDFLAGS_UDEV := $(shell pkg-config --libs libudev)

SRCS := bt_detector_dbus.c

OBJS := $(SRCS:.c=.o)

TARGET := bt_detector_dbus wifi_detector process_detector gateway_detector dev_detector

all: $(TARGET)

bt_detector_dbus: bt_detector_dbus.o
	$(CC) $(CFLAGS) -o $@ bt_detector_dbus.o $(LDFLAGS)

wifi_detector: wifi_detector.o
	$(CC) $(CFLAGS) -o $@ wifi_detector.o $(LDFLAGS)

process_detector: process_detector.o
	$(CC) $(CFLAGS) -o $@ process_detector.o $(LDFLAGS)

gateway_detector: gateway_detector.o
	$(CC) $(CFLAGS) -o $@ gateway_detector.o $(LDFLAGS)

dev_detector: dev_detector.o
	$(CC) $(CFLAGS) -o $@ dev_detector.o $(LDFLAGS) $(LDFLAGS_UDEV)

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f *.o $(TARGET)
