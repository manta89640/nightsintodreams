# DSi build. Run from the top level with `make dsi`; needs devkitPro nds-dev.
# Output goes to build/dsi/, like every other generated file.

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
LDFLAGS := -specs=$(CALICO)/share/ds9.specs -g $(ARCH) -Wl,-Map,$(TARGET).map \
           -L$(CALICO)/lib -L$(LIBNDS)/lib
LIBS    := -lfat -lnds9 -lcalico_ds9

BANNER  := NiGHTS into Dreams... port;DSi build;Needs your own game files

.PHONY: all clean
all: $(TARGET).nds

$(TARGET).nds: $(TARGET).elf
	ndstool -c $@ -9 $< -7 $(CALICO)/bin/ds7_maine.elf -b $(CALICO)/share/nds-icon.bmp "$(BANNER)"

$(TARGET).elf: $(OBJECTS)
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

$(OUT)/obj/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) -MMD -MP $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(OUT)

-include $(OBJECTS:.o=.d)
