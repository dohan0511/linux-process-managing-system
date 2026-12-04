CC = gcc
CFLAGS = -Wall -Wextra -O2

TARGET = watchdog worker3

all: $(TARGET)

watchdog: watchdog.c
	$(CC) $(CFLAGS) -o $@ $<

worker3: worker3.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)

.PHONY: all clean