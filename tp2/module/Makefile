obj-m:=hello.o led.o led_timer.o led_proc.o
KERNEL_SOURCE=../../emb/linux-socfpga
CFLAGS_MODULE=-fno-pic

all:
	make -C $(KERNEL_SOURCE) M=$(PWD) modules
clean:
	make -C $(KERNEL_SOURCE) M=$(PWD) clean
install:
	make -C $(KERNEL_SOURCE) M=$(PWD) install
