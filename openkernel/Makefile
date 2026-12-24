# The open kernel: FreeRTOS V11.3.2 with a port to the E-M10's MN103S cores.
# `make` builds build/kernel.bin, a flat image for the address the SoC's
# loader puts block 00 at; `./run.sh` boots it in em10emu.
#
# `make splice` builds build/splice.elf instead: the same kernel linked into
# the camera's own block 00 — code in the padding, a stub at every entry
# point of the stock kernel, and the camera's real tasks on top of it.
# `./splice.sh` writes that into a firmware image and boots it.
SHELL = /bin/bash
X = ../xbin/bin/mn10300-elf-
CC = $(X)gcc
K = third_party/FreeRTOS-Kernel
B = build

CFLAGS = -O2 -mno-am33 -ffreestanding -fno-builtin -fno-pic -fno-common \
	-fno-tree-loop-distribute-patterns -Wall -Wextra -Wno-unused-parameter \
	-I. -Iinclude -Iport -Iboard -Iitron -Iconfig -Iabi -I$(K)/include

COMMON = board/board.c board/libc.c port/port.c \
	itron/itron.c config/camera.c abi/abi.c \
	$(K)/tasks.c $(K)/queue.c $(K)/list.c $(K)/timers.c $(K)/event_groups.c \
	$(K)/stream_buffer.c $(K)/portable/MemMang/heap_4.c

SRC = main.c itron/selftest.c abi/selftest.c $(COMMON)
ASM = board/start.S port/portasm.S abi/abi.S

SPLICE_SRC = splice.c abi/trap.c $(COMMON)
SPLICE_ASM = board/splice.S port/portasm.S abi/abi.S abi/traps.S

all: $(B)/kernel.bin
splice: $(B)/splice.elf

$(B):
	mkdir -p $@

$(B)/kernel.elf: $(SRC) $(ASM) board/kernel.ld FreeRTOSConfig.h port/portmacro.h board/board.h itron/itron.h config/camera_config.h abi/abi.h | $(B)
	$(CC) $(CFLAGS) -nostdlib -T board/kernel.ld -Wl,-Map,$(B)/kernel.map -o $@ $(ASM) $(SRC) -lgcc
	../tools/isacheck.sh $@
	$(X)size $@

$(B)/kernel.bin: $(B)/kernel.elf
	$(X)objcopy -O binary $< $@

HDR = FreeRTOSConfig.h port/portmacro.h board/board.h itron/itron.h \
	config/camera_config.h abi/abi.h

$(B)/splice.elf: $(SPLICE_SRC) $(SPLICE_ASM) board/splice.ld abi/traps.ld $(HDR) | $(B)
	$(CC) $(CFLAGS) -DSPLICE -nostdlib -T board/splice.ld -L abi \
		-Wl,-Map,$(B)/splice.map -o $@ $(SPLICE_ASM) $(SPLICE_SRC) -lgcc
	../tools/isacheck.sh $@
	$(X)size $@

clean:
	rm -rf $(B)

.PHONY: all splice clean
