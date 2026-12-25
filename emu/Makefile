CFLAGS ?= -O2 -g -Wall -Wno-unused-variable -Wno-unused-but-set-variable -Wno-parentheses
OBJ = main.o models.o cpu.o mem.o soc.o nand.o hle.o intc.o adc.o gpio.o sio.o fe.o dcon.o eng.o ipu.o ui.o sd.o mec.o lens.o stb.o img.o wlan.o
# the -w window needs SDL2 (sdl2-compat is fine); without it -w is refused
ifeq ($(shell pkg-config --exists sdl2 && echo y),y)
ui.o: CFLAGS += -DEMU_UI $(shell pkg-config --cflags sdl2)
LIBS = $(shell pkg-config --libs sdl2) -lpthread
endif

em10emu: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) -lm -ljpeg $(LIBS)

cpu.o: cpu.c isa.inc emu.h
$(filter-out cpu.o,$(OBJ)): emu.h models.h

isa.inc: gen.py isa/mn10300.igen isa/am33.igen isa/am33-2.igen isa/em10.igen
	python3 gen.py $@

clean:
	rm -f em10emu $(OBJ) isa.inc
