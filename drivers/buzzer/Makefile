CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(CURDIR)

obj-m += buzzer.o

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
