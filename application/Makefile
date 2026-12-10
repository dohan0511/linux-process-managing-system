CC = gcc
CFLAGS = -Wall -Wextra -O2

TARGET = watchdog worker1 worker2 worker3

all: $(TARGET)

watchdog: watchdog.c hardware.c watchdog.h hardware.h
	$(CC) $(CFLAGS) -o $@ watchdog.c hardware.c

worker1: worker1.c
	$(CC) $(CFLAGS) -o $@ $<

worker2: worker2.c
	$(CC) $(CFLAGS) -o $@ $<

worker3: worker3.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET) *.o

.PHONY: all clean