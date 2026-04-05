CC:=gcc
CFLAGS := -Wall -I../include $(shell pkg-config --cflags gio-2.0)
LDFLAGS := $(shell pkg-config --libs gio-2.0)

SRCS := bt_detector.c 

OBJS := $(SRCS:.c=.o)

TARGET := bt_detector

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(TARGET)