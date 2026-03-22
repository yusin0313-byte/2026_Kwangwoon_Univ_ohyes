CC=gcc
CFLAGS= -Wall
LDFLAGS = -L/usr/lib/x86_64-linux-gnu -lfuse3 -lpthread 
#뭔가 버전이 안맞아서 LDFLAGS를 해줘야 하나봄
MYFUSE= `pkg-config fuse3 --cflags --libs`
fuse_passthrough: fuse_passthrough.c
	@echo "flag used ver: $(MYFUSE)"
	$(CC) $(CFLAGS) fuse_passthrough.c $(MYFUSE) -o fuse_passthrough $(LDFLAGS)
	
