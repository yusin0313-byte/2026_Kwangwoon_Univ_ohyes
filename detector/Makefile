CC:=gcc
CFLAGS := -Wall -I../include $(shell pkg-config --cflags gio-2.0 libudev)
# ncursesw(와이드 문자판) — 한글 BT 이름·SSID 를 TUI 에 그리려면 필요하다
LDFLAGS := -lncursesw $(shell pkg-config --libs gio-2.0)
LDFLAGS_UDEV := $(shell pkg-config --libs libudev)

SRCS := bt_detector_dbus.c

OBJS := $(SRCS:.c=.o)

TARGET := bt_detector_dbus wifi_detector process_detector gateway_detector dev_detector
TRACE_SRC := ../src/tail_latency_trace.c
TRACE_OBJ := tail_latency_trace.o

all: $(TARGET)

bt_detector_dbus: bt_detector_dbus.o $(TRACE_OBJ)
	$(CC) $(CFLAGS) -o $@ bt_detector_dbus.o $(TRACE_OBJ) $(LDFLAGS) -lrt

wifi_detector: wifi_detector.o $(TRACE_OBJ)
	$(CC) $(CFLAGS) -o $@ wifi_detector.o $(TRACE_OBJ) $(LDFLAGS) -lrt

process_detector: process_detector.o $(TRACE_OBJ)
	$(CC) $(CFLAGS) -o $@ process_detector.o $(TRACE_OBJ) $(LDFLAGS) -lrt

gateway_detector: gateway_detector.o $(TRACE_OBJ)
	$(CC) $(CFLAGS) -o $@ gateway_detector.o $(TRACE_OBJ) $(LDFLAGS) -lrt

dev_detector: dev_detector.o $(TRACE_OBJ)
	$(CC) $(CFLAGS) -o $@ dev_detector.o $(TRACE_OBJ) $(LDFLAGS) $(LDFLAGS_UDEV) -lrt

$(TRACE_OBJ): $(TRACE_SRC)
	$(CC) $(CFLAGS) -c -o $@ $(TRACE_SRC)

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f *.o $(TARGET)
