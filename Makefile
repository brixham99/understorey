# Understorey - Modern Game Studio
# Build natively on the Raspberry Pi 5:  make        (or: make run / make shot)
# Needs: libgbm-dev libegl-dev libgles-dev libdrm-dev
CC      ?= gcc
ARCH    := $(shell uname -m)
ifeq ($(ARCH),aarch64)
  CPUFLAGS := -mcpu=cortex-a76
else
  CPUFLAGS := -march=native
endif
CFLAGS  ?= -O2 -pipe $(CPUFLAGS) -ffast-math -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter
LDLIBS  := -lm

all: bin/understorey

# World and game logic come from games/understorey-sw (the software original); its
# rasteriser is linked away. The GPU game is what bin/understorey and play.sh launch.
GLLIBS   := -lEGL -lGLESv2 -lgbm -ldrm
GLCFLAGS := $(subst -O2,-Os,$(CFLAGS)) -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-stack-protector -I/usr/include/libdrm -ffunction-sections -fdata-sections -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable
GLENGINE := engine/gl.c engine/input.c engine/noise.c engine/loop.c engine/display.c engine/raster.c
GLEOBJ   := $(GLENGINE:%.c=obj-gl/%.o)
GLSHADERS := $(sort $(wildcard games/understorey/shaders/*))

obj-gl/engine/%.o: engine/%.c engine/*.h
	@mkdir -p $(dir $@)
	$(CC) $(GLCFLAGS) -Iengine -c $< -o $@

obj-gl/understorey/shaders.h: $(GLSHADERS)
	@mkdir -p $(dir $@)
	@for f in $(GLSHADERS); do n=$$(basename $$f | tr '.-' '__'); echo "static const char S_$$n[] ="; \
	  sed -e 's,/\*.*\*/,,g' -e 's/^[ \t]*//' -e 's/[ \t]*$$//' -e '/^$$/d' \
	      -e 's# *\([]+=*/<>,;:?(){}\&|![-]\) *#\1#g' -e 's/"/\\"/g' -e 's/^/"/' -e 's/$$/\\n"/' $$f; echo ";"; done > $@

# Procedural sound is compiled in (engine/audio.c, games/understorey/sound.c).
# libpulse-simple / ALSA are dlopen()ed at run time; no extra build deps.
obj-gl/games/understorey/understorey.o: games/understorey/understorey.c games/understorey/sound.c games/understorey-sw/understorey.c obj-gl/understorey/shaders.h engine/*.h
	@mkdir -p $(dir $@)
	$(CC) $(GLCFLAGS) -DUNDERSTOREY_SOUND -Iengine -Iobj-gl/understorey -c $< -o $@

bin/understorey: obj-gl/games/understorey/understorey.o obj-gl/engine/audio.o $(GLEOBJ)
	@mkdir -p bin
	$(CC) $(GLCFLAGS) -Wl,--gc-sections -Wl,-z,max-page-size=16384 -Wl,-z,norelro -Wl,-z,common-page-size=64 -Wl,--hash-style=gnu -Wl,--build-id=none -o $@ $^ $(LDLIBS) $(GLLIBS) -lpthread
	strip $@

.SECONDARY:

run: all
	tools/play.sh understorey

shot: all
	bin/understorey --headless --seconds 3 --shot shots/understorey.ppm --shot-frame 150

size: all
	@ls -l bin/ && du -ch engine games | tail -1

clean:
	rm -rf obj obj-gl bin

.PHONY: all run shot size clean
