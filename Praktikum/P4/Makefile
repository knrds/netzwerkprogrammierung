CC = cc
CFLAGS = -std=c11 -Wall -Wextra -g

all: gamepeer

gamepeer: gamepeer.c wrapper.h 4clib.c 4clib.h cblib.c cblib.h
	$(CC) $(CFLAGS) gamepeer.c 4clib.c cblib.c -o gamepeer

clean:
	rm -f gamepeer

.PHONY: all clean
