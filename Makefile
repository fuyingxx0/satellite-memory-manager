KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

obj-m := cdrvr.o
cdrvr-objs := cdrvr_main.o cdrvr_read.o cdrvr_write.o cdrvr_ioctl.o

all: module

module:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
