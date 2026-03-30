CC:=gcc
CFLAGS := -Wall -I../include

SRCS := bt_detector.c 

OBJS := $(SRCS:.c=.o)

TARGET := bt_detector

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)


%.o:%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(TARGET)