CROSS   ?= arm-none-eabi-
CC      := $(CROSS)gcc
GCCINC  := $(shell $(CC) -print-file-name=include)
CFLAGS  := -mcpu=cortex-a15 -marm -mfloat-abi=soft -mno-unaligned-access -O2 -g \
           -ffreestanding -fno-builtin -nostdinc -isystem $(GCCINC) -Icompat \
           -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-format -fno-common
OBJS    := start.o mon.o lib.o udc-dwc3.o

all: cpu1mon.bin

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<
%.o: %.S
	$(CC) $(CFLAGS) -c -o $@ $<

cpu1mon.elf: $(OBJS) mon.ld
	$(CC) $(CFLAGS) -nostdlib -Wl,-T,mon.ld -Wl,--build-id=none -o $@ $(OBJS) -lgcc

cpu1mon.bin: cpu1mon.elf
	$(CROSS)objcopy -O binary $< $@
	@$(CROSS)size $<

clean:
	rm -f *.o cpu1mon.elf cpu1mon.bin
