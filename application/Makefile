CC = gcc
CFLAGS = -Wall -Wextra -O2

TARGET = watchdog worker1 worker2 worker3

all: $(TARGET)

watchdog: watchdog.c
	$(CC) $(CFLAGS) -o $@ $<

worker1: worker1.c
	$(CC) $(CFLAGS) -o $@ $<

worker2: worker2.c
	$(CC) $(CFLAGS) -o $@ $<

worker3: worker3.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)

.PHONY: all clean