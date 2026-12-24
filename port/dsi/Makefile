# DSi build. Run from the top level with `make dsi`; needs devkitPro nds-dev and
# the extracted game files, which go into the ROM's NitroFS. Output goes to
# build/dsi/, like every other generated file, and is never committed.

ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set; install devkitPro and run `sudo dkp-pacman -S nds-dev`)
endif
DEVKITARM ?= $(DEVKITPRO)/devkitARM
include $(DEVKITARM)/ds_rules

ROOT   := $(abspath ../..)
# The live flight ROM is build/dsi/nights.nds. The builds
# that check the port instead each have a folder of their own, so they never
# take its place:
#   BOOT_CHECK=1       build/dsi/check   the boot check tools/dsi_run.py reads
#   PACE_SOAK=1        build/dsi/soak    the boot check with each stage's whole demo paced
#   LIVE_SOAK=1        build/dsi/live    40 seconds of live flight paced in each dream, nothing else
#   CAPTURE_SERIES=n   build/dsi/series  screenshots of landscape n's demo (tools/parity_frames.py)
ifdef CAPTURE_SERIES
OUT    := $(ROOT)/build/dsi/series
else ifdef LIVE_SOAK
OUT    := $(ROOT)/build/dsi/live
else ifdef PACE_SOAK
OUT    := $(ROOT)/build/dsi/soak
else ifdef BOOT_CHECK
OUT    := $(ROOT)/build/dsi/check
else
OUT    := $(ROOT)/build/dsi
endif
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
ifdef LIVE_SOAK
CFLAGS  += -DBOOT_CHECK -DLIVE_SOAK
else ifdef PACE_SOAK
CFLAGS  += -DBOOT_CHECK -DPACE_SOAK
else ifdef CAPTURE_SERIES
CFLAGS  += -DBOOT_CHECK -DCAPTURE_SERIES=$(CAPTURE_SERIES) \
           $(foreach v,SERIES_FIRST SERIES_STEP SERIES_FRAMES,$(if $($(v)),-D$(v)=$($(v))))
else ifdef BOOT_CHECK
CFLAGS  += -DBOOT_CHECK
endif
CFLAGS  += -DTERRAIN_PROFILE=terrain_clock
LDFLAGS := -specs=$(CALICO)/share/ds9.specs -g $(ARCH) -Wl,-Map,$(TARGET).map \
           -L$(CALICO)/lib -L$(LIBNDS)/lib
LIBS    := -lfilesystem -lfat -lnds9 -lcalico_ds9 -lm

# The game files packed into the ROM (prepared by the top-level `make dsi`).
NITRO_DIR ?= $(ROOT)/build/dsi/nitro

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
	rm -rf $(ROOT)/build/dsi

-include $(OBJECTS:.o=.d)
