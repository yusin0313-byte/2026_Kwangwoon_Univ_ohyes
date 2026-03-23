CC = gcc
CFLAGS = $(shell pkg-config fuse3 --cflags)
LDFLAGS = $(shell pkg-config fuse3 --libs)

TARGET = myfs
SRC = myfs.c
MNT = /tmp/mnt

all: build

build:
	$(CC) $(SRC) -o $(TARGET) $(CFLAGS) $(LDFLAGS)

run: umount build
	mkdir -p /tmp/fuse_root_a
	mkdir -p /tmp/fuse_root_b
	mkdir -p $(MNT)
	./$(TARGET) $(MNT) -f

umount:
	fusermount3 -u $(MNT) 2>/dev/null || fusermount -u $(MNT) 2>/dev/null

clean:
	rm -f $(TARGET)
