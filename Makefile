# NiGHTS into Dreams... decompilation
# Put your own dump (cue + bins) in dump/ and run `make setup`.

REGION  ?= usa
# Redump file names contain spaces, so the cue is found by the shell rather than make.
CUE     ?= $(shell ls dump/*.cue 2>/dev/null | head -n 1)
EXTRACT := extracted/$(REGION)
PYTHON  ?= python3

TOOLCHAIN ?= toolchain/bin
OBJDIFF := $(TOOLCHAIN)/objdiff-cli
AS      := $(TOOLCHAIN)/sh-elf-as
LD      := $(TOOLCHAIN)/sh-elf-ld
OBJCOPY := $(TOOLCHAIN)/sh-elf-objcopy
ASFLAGS := --isa=sh2 -big -I include

BUILD   := build/$(REGION)
MAIN    := 0NIGHTS
MAIN_CFG := config/$(REGION)/$(MAIN).toml

.PHONY: all setup extract unpack verify ghidra split check report upload test refc export-asm toolchain snd-ref dsi dsi-test clean distclean

all: check

setup: extract unpack verify

extract: $(EXTRACT)/manifest.txt

$(EXTRACT)/manifest.txt:
	@test -n "$(CUE)" || (echo "no .cue found in dump/"; exit 1)
	$(PYTHON) tools/extract_disc.py "$(CUE)" $(EXTRACT)

unpack: $(EXTRACT)/manifest.txt
	$(PYTHON) tools/unpack_prs.py $(EXTRACT)/files $(EXTRACT)/prs

verify: $(EXTRACT)/manifest.txt
	$(PYTHON) tools/verify.py config/$(REGION)/files.sha1 $(EXTRACT)

ghidra: $(EXTRACT)/manifest.txt
	tools/ghidra/import.sh

toolchain: $(AS) $(OBJDIFF)

$(AS):
	tools/build_binutils.sh

$(OBJDIFF):
	tools/get_objdiff.sh

# Regenerate assembly from the dump. The output is derived from the game and stays in
# build/; units that have been reviewed live in src/ and are linked in their place.
SRC_FILES := $(shell find src -name '*.s' -o -name '*.c' -o -name '*.nc' 2>/dev/null | sort)
# Adding or removing a src/ file changes which object is linked, so force a re-split.
# (Deleting the outputs rather than comparing mtimes: make 3.81 has 1 s resolution.)
SRC_LIST  := $(BUILD)/src_files.txt
$(shell mkdir -p $(BUILD); echo "$(SRC_FILES)" | cmp -s - $(SRC_LIST) || \
	{ echo "$(SRC_FILES)" > $(SRC_LIST); rm -f $(BUILD)/$(MAIN).ld $(BUILD)/units.mk; })

split: $(BUILD)/$(MAIN).ld

SYMBOL_FILES := config/$(REGION)/symbols.txt $(wildcard config/$(REGION)/symbols/*.txt)

$(BUILD)/$(MAIN).ld $(BUILD)/units.mk: $(MAIN_CFG) $(SYMBOL_FILES) config/$(REGION)/units.txt \
		include/saturn.inc tools/split.py tools/sh2analyze.py tools/sh2dis.py $(SRC_LIST)
	$(PYTHON) tools/split.py $(MAIN_CFG)

-include $(BUILD)/units.mk

TARGET_OBJS := $(UNITS:%=$(BUILD)/asm/%.o)
BASE_OBJS   := $(SRC_UNITS:%=$(BUILD)/src/%.o)
# A C unit is only linked once units.txt marks it complete; until then it is just
# the objdiff base for the functions written so far.
LINK_OBJS   := $(foreach u,$(UNITS),$(if $(filter $(u),$(LINKED_UNITS)),$(BUILD)/src/$(u).o,$(BUILD)/asm/$(u).o))

$(BUILD)/asm/%.s: $(BUILD)/$(MAIN).ld ;

$(BUILD)/asm/%.o: $(BUILD)/asm/%.s include/macro.inc | $(AS)
	$(AS) $(ASFLAGS) -o $@ $<

ASM_INCLUDES := $(shell find include -name '*.inc' 2>/dev/null)

$(BUILD)/src/%.o: src/%.s $(ASM_INCLUDES) | $(AS)
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) -o $@ $<

# C goes through Hitachi SHC (under wine) and tools/shc2gas.py.
C_HEADERS := $(shell find include -name '*.h' 2>/dev/null)

$(BUILD)/src/%.s: src/%.c $(C_HEADERS) tools/shc.py tools/shc2gas.py
	$(PYTHON) tools/shc.py cc $< $@

# Game units in the c2asm dialect (docs/c2asm.md).
NC_HEADERS := $(shell find include -name '*.nch' 2>/dev/null)

$(BUILD)/src/%.s: src/%.nc $(NC_HEADERS) $(wildcard tools/c2asm/*.py)
	@mkdir -p $(dir $@)
	$(PYTHON) tools/c2asm compile $< -o $@

$(BUILD)/src/%.o: $(BUILD)/src/%.s | $(AS)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/$(MAIN).elf: $(BUILD)/$(MAIN).ld $(LINK_OBJS)
	$(LD) -T $(BUILD)/$(MAIN).ld -Map $(BUILD)/$(MAIN).map -o $@

$(BUILD)/$(MAIN): $(BUILD)/$(MAIN).elf
	$(OBJCOPY) -O binary $< $@

# The rebuilt program must be byte-identical to the original.
check: $(BUILD)/$(MAIN)
	@echo "$$(grep '^sha1' $(MAIN_CFG) | cut -d'"' -f2)  $(BUILD)/$(MAIN)" | shasum -a 1 -c -
	@diff -rq -x '*.o' $(BUILD)/asm/game asm/game >/dev/null 2>&1 || \
		echo "note: asm/game is out of date with the split; run make export-asm"

# Snapshot of the generated (not yet reviewed) game assembly, committed so the code
# can be read and reviewed without a dump. Reviewed units move to src/game/.
export-asm: split
	@rm -rf asm/game && mkdir -p asm && cp -R $(BUILD)/asm/game asm/game && rm -f asm/game/*.o
	@echo "exported $$(ls asm/game/*.s | wc -l | tr -d ' ') game units to asm/game"

# The sound player's reference: the game's own driver on Mednafen's 68000 and SCSP,
# fetched into build/. With it built, tests/test_snd.py checks the player against it.
snd-ref:
	sh tools/build_snd_ref.sh

test: | $(AS)
	$(PYTHON) tests/test_sh2dis.py
	$(PYTHON) tests/test_shc2gas.py
	$(PYTHON) tests/test_c2asm.py
	$(PYTHON) tests/test_prs_c.py
	$(PYTHON) tests/test_snd.py
	$(PYTHON) tests/test_snd_fast.py
	$(PYTHON) tests/test_terrain_port.py
	$(PYTHON) tests/test_model_port.py
	$(PYTHON) tests/test_game_port.py
	$(PYTHON) tests/test_objects_port.py
	$(PYTHON) tests/test_museum_port.py
	$(PYTHON) tests/test_boss_port.py
	$(PYTHON) tests/test_shared_port.py
	$(PYTHON) tests/test_sfx_port.py
	$(PYTHON) tests/test_walk_port.py
	$(PYTHON) tests/test_front_port.py
	$(PYTHON) tests/test_select_port.py
	$(PYTHON) tests/test_scores_port.py
	$(PYTHON) tests/test_save_port.py
	$(PYTHON) tests/test_sky_port.py

# Readable C kept beside dialect units (<unit>.ref.c): compile it with SHC and
# report per function how close it is to the original.
refc: check
	$(PYTHON) tools/refcheck.py

# objdiff progress report, and upload to bytematch.dev. The game can't be built in
# public CI, so reports are uploaded from a machine with a dump. Needs BYTEMATCH_TOKEN
# (create one on the project's manage page).
BYTEMATCH := https://bytematch.dev/api/v1/projects/manta89640/nightsintodreams/reports

report: check $(TARGET_OBJS) $(BASE_OBJS) | $(OBJDIFF)
	$(OBJDIFF) report generate -o $(BUILD)/report.json

upload: report
	@test -n "$$BYTEMATCH_TOKEN" || (echo "set BYTEMATCH_TOKEN first"; exit 1)
	@test -z "$$(git status --porcelain -- config include src tools objdiff.json)" || \
		(echo "commit your changes first: the report is tagged with HEAD"; exit 1)
	gzip -c $(BUILD)/report.json | curl --fail -sS -X POST \
		-H "Authorization: Bearer $$BYTEMATCH_TOKEN" -H "Content-Encoding: gzip" \
		--data-binary @- \
		"$(BYTEMATCH)?version=$(REGION)&commit=$$(git rev-parse HEAD)&commit_message=$$(git log -1 --format=%s | tr -d "\n" | jq -sRr @uri)"

# DSi port (port/dsi/), built with devkitPro nds-dev. The ROM carries the game files
# (from `make setup`) in its NitroFS, plus the data the port derives from them, so
# it is built from your own dump and must never be shared or committed.
DEVKITPRO ?= /opt/devkitpro
DSI_NITRO := build/dsi/nitro

$(DSI_NITRO)/port/VDP2_13.BIN: $(EXTRACT)/manifest.txt tools/vdp2_snapshot.py tools/vdp2_dump.py
	$(PYTHON) tools/vdp2_snapshot.py $(DSI_NITRO)/port

$(DSI_NITRO)/.stamp: $(EXTRACT)/manifest.txt $(DSI_NITRO)/port/VDP2_13.BIN
	rsync -a --exclude EXTRA $(EXTRACT)/files/ $(DSI_NITRO)/
	touch $@

# build/dsi/nights.nds starts at the title.
dsi: $(DSI_NITRO)/.stamp
	$(MAKE) -C port/dsi DEVKITPRO=$(DEVKITPRO) NITRO_DIR=$(abspath $(DSI_NITRO))

# build/dsi/check/nights.nds runs the boot check instead (the landscapes' captures, the
# sound's and the pacing's timings) and reports it to tools/dsi_run.py.
dsi-check: $(DSI_NITRO)/.stamp
	$(MAKE) -C port/dsi DEVKITPRO=$(DEVKITPRO) NITRO_DIR=$(abspath $(DSI_NITRO)) BOOT_CHECK=1

# Boots the check ROM in melonDS and checks its screenshot. Needs melonDS, ../ds-bug-lab
# and your DS/DSi dumps (DSI_BIOS_DIR=<folder>), so it is not part of `make test`.
dsi-test: dsi-check
	$(PYTHON) tests/test_dsi_tileview.py

clean:
	rm -rf build

distclean: clean
	rm -rf extracted
