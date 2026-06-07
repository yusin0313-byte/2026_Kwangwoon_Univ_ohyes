CC = gcc
CFLAGS = -Wall -g $(shell pkg-config --cflags glib-2.0)
LIBS = $(shell pkg-config --libs glib-2.0)
INCLUDES = -I../include

TARGET = ext_helper
SRC = ext_helper.c

$(TARGET): $(SRC)
	     	$(CC) $(CFLAGS) $(INCLUDES) -o $(TARGET) $(SRC)
clean:
	rm -f $(TARGET)
