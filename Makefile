# Modern Game Studio - build natively on the Pi 5:  make        (or: make run / make shot)
CC      ?= gcc
ARCH    := $(shell uname -m)
ifeq ($(ARCH),aarch64)
  CPUFLAGS := -mcpu=cortex-a76
else
  CPUFLAGS := -march=native
endif
CFLAGS  ?= -O2 -pipe $(CPUFLAGS) -ffast-math -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter
LDLIBS  := -lm

ENGINE  := engine/display.c engine/input.c engine/raster.c engine/noise.c engine/loop.c
EOBJ    := $(ENGINE:%.c=obj/%.o)
GAMES   := understorey

all: $(GAMES:%=bin/%)

obj/%.o: %.c engine/*.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Iengine -c $< -o $@

obj/libmgs.a: $(EOBJ)
	ar rcs $@ $^

define GAME_RULE
bin/$(1): obj/games/$(1)/$(1).o obj/libmgs.a
	@mkdir -p bin
	$$(CC) $$(CFLAGS) -o $$@ $$^ $$(LDLIBS)
	strip $$@
endef
$(foreach g,$(GAMES),$(eval $(call GAME_RULE,$(g))))

.SECONDARY:

run: all
	tools/play.sh understorey

shot: all
	bin/understorey --headless --seconds 3 --shot shots/understorey.ppm --shot-frame 150

size: all
	@ls -l bin/ && du -ch engine games | tail -1

clean:
	rm -rf obj bin

.PHONY: all run shot size clean
