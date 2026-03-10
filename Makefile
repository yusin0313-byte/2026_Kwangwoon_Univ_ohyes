CC=gcc
monitor: context_monitor.c
	$(CC) context_monitor.c  -o context_monitor 

clean:
	rm -f *.o context_monitor