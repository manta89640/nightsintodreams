# DSi build. Run from the top level with `make dsi`; needs devkitPro nds-dev and
# the extracted game files, which go into the ROM's NitroFS. Output goes to
# build/dsi/, like every other generated file, and is never committed.

ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set; install devkitPro and run `sudo dkp-pacman -S nds-dev`)
endif
DEVKITARM ?= $(DEVKITPRO)/devkitARM
include $(DEVKITARM)/ds_rules

ROOT   := $(abspath ../..)
OUT    := $(ROOT)/build/dsi
TARGET := $(OUT)/nights

SOURCES := $(wildcard $(ROOT)/port/dsi/*.c) $(wildcard $(ROOT)/port/common/*.c)
OBJECTS := $(patsubst $(ROOT)/%.c,$(OUT)/obj/%.o,$(SOURCES))

ARCH    := -march=armv5te -mtune=arm946e-s
CFLAGS  := -std=gnu11 -g -O2 -Wall -Wextra -ffunction-sections -fdata-sections $(ARCH) \
           -DARM9 $(_EXTRADEFS) -I$(ROOT)/port -I$(LIBNDS)/include
# The music's mixing loops and their buffers go in the ARM9's fast memory (ITCM, DTCM).
CFLAGS  += '-DSND_FAST_CODE=__attribute__((section(".itcm.snd")))' \
           '-DSND_FAST_WORK=__attribute__((section(".sbss.snd")))'
# So do the terrain's, the models' and the 3D translator's per-polygon loops.
CFLAGS  += '-DPORT_HOT=__attribute__((section(".itcm.port")))'
CFLAGS  += -DTERRAIN_MAX_QUADS=1200
ifdef PACE_SOAK
CFLAGS  += -DPACE_SOAK
endif
CFLAGS  += -DTERRAIN_PROFILE=terrain_clock
ifdef TGX_DEBUG
CFLAGS  += -DTGX_DEBUG=$(TGX_DEBUG)
endif
LDFLAGS := -specs=$(CALICO)/share/ds9.specs -g $(ARCH) -Wl,-Map,$(TARGET).map \
           -L$(CALICO)/lib -L$(LIBNDS)/lib
LIBS    := -lfilesystem -lfat -lnds9 -lcalico_ds9 -lm

# The game files packed into the ROM (prepared by the top-level `make dsi`).
NITRO_DIR ?= $(OUT)/nitro

BANNER  := NiGHTS into Dreams... port;DSi build;Built from your own game files

.PHONY: all clean
all: $(TARGET).nds

$(TARGET).nds: $(TARGET).elf $(NITRO_DIR)/.stamp
	ndstool -c $@ -9 $< -7 $(CALICO)/bin/ds7_maine.elf -b $(CALICO)/share/nds-icon.bmp "$(BANNER)" \
		-d $(NITRO_DIR)

$(TARGET).elf: $(OBJECTS)
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

$(OUT)/obj/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) -MMD -MP $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(OUT)

-include $(OBJECTS:.o=.d)
