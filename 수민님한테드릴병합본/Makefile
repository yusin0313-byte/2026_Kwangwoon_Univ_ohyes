CC = gcc
CFLAGS = `pkg-config fuse3 --cflags`
LDFLAGS = `pkg-config fuse3 --libs`

TARGET = myfs
SRC = myfs.c
MNT = /tmp/mnt

all: build

build:
	$(CC) $(SRC) -o $(TARGET) $(CFLAGS) $(LDFLAGS)

run: build
	mkdir -p /tmp/fuse_root_a
	mkdir -p /tmp/fuse_root_b
	mkdir -p $(MNT)
	./$(TARGET) $(MNT) -f

umount:
	fusermount3 -u $(MNT) || fusermount -u $(MNT)

clean:
	rm -f $(TARGET)
