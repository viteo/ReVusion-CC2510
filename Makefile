# CC2510 firmware (CC2510F32, SDCC 4.x)
#
#   make BOARD=<board>                  -> build/firmware-<board>.hex
#   make BOARD=<board> bootloader       -> build/bootloader-<board>.hex
#   make BOARD=<board> app              -> build/app-ota-<board>.hex + .bin
#   make BOARD=<board> hwtest           -> build/*-<board>.hex (bootloader, app and all hwtest/*.c)
#   make BOARD=<board> flash [FILE=..] [PORT=..]  -> write to the chip and run
#                                                 (default build/firmware-<board>.hex)
#   make BOARD=<board> preview TEXT=f.txt [ROT=0|90|180|270]
#                                        -> render a note to build/preview-<board>.ppm
#   make BOARD=<board> compile_commands  -> generate compile_commands.json for clangd / LSP
#   make erase [PORT=..]                -> chip erase (clears MCU lock) + unlock NTAG over I2C
#   make ntag-unlock [PORT=..]          -> clear NTAG RF write protection over I2C
#   make diag [PORT=..]                 -> read the diagnostic record from the chip
#   make clean
#
# PORT defaults to COM44. <board> is the name printed on the tag, shortened:
#   <model code>-<size>-<colour>
#   gl340-42-bwr  = VUSION 4.2 BWR GL340
#   gu440-26-bwr  = VUSION 2.6 BWR GU440

PORT      ?= COM44
SDCC      ?= sdcc
PACKIHX   ?= packihx
SDOBJCOPY ?= sdobjcopy
PYTHON    ?= python
HOSTCC    ?= cc

# One firmware tree, several tag boards: hardware differences live in
# src/board/board.h (geometry, panel profile, capabilities).
#   BOARD                 the board selected on the command line
#   BOARDS                every board this tree knows
#   BOARD_DEFINE_<board>  the C macro (src/board/board.h) a board selects
# A board ID is the name printed on the tag, shortened to <model>-<size>-<colour>.
# BOARD is required for every target that builds or talks to a tag.
BOARDS        := gl340-42-bwr gu440-26-bwr
# Add the ID to BOARDS and its macro here when adding a board.
BOARD_DEFINE_gl340-42-bwr := BOARD_GL340_42_BWR
BOARD_DEFINE_gu440-26-bwr := BOARD_GU440_26_BWR
# Every board must map to a C macro (a typo here would silently build the
# default profile or none at all).
$(foreach b,$(BOARDS),$(if $(BOARD_DEFINE_$(b)),,$(error no BOARD_DEFINE for board '$(b)')))
# Targets that work without a board; everything else requires BOARD.
# Only the programmer port matters for erase/ntag-unlock/diag, and clean
# touches no board files.
BOARDLESS     := clean erase ntag-unlock diag
GOALS         := $(if $(MAKECMDGOALS),$(MAKECMDGOALS),all)
ifneq ($(BOARD),)
ifeq ($(filter $(BOARD),$(BOARDS)),)
$(error unknown BOARD '$(BOARD)': use one of: $(BOARDS))
endif
else ifneq ($(filter-out $(BOARDLESS),$(GOALS)),)
$(error BOARD is not set: pass BOARD=<board>, one of: $(BOARDS))
endif

BOARD_CFLAGS := $(if $(BOARD),-D$(BOARD_DEFINE_$(BOARD)))
OUT_DIR := build
OBJ_DIR := $(OUT_DIR)/obj/$(BOARD)
FILE    ?= $(OUT_DIR)/firmware-$(BOARD).hex

CFLAGS         := -mmcs51 --model-large --opt-code-size --std-sdcc11 -Isrc $(BOARD_CFLAGS)
# XRAM ends at 0xFCFF: 0xFD00.. holds the diag record (src/diag.h)
BOOT_LDFLAGS   := --out-fmt-ihx --code-loc 0x0000 --code-size 0x0800 \
                  --xram-loc 0xF500 --xram-size 0x0800 --iram-size 0x100
APP_LDFLAGS    := --out-fmt-ihx --code-loc 0x0800 --code-size 0x7400 \
                  --xram-loc 0xF000 --xram-size 0x0D00 --iram-size 0x100
HWTEST_LDFLAGS := --out-fmt-ihx --code-loc 0x0000 --code-size 0x8000 \
                  --xram-loc 0xF000 --xram-size 0x0D00 --iram-size 0x100
HOSTCFLAGS     := -O1 -g -Wall -D_CRT_SECURE_NO_WARNINGS $(BOARD_CFLAGS) -D__xdata= -D__data= -D__code= -D'__at(x)=' -Isrc

HDRS        := $(wildcard src/*.h src/hal/*.h src/board/*.h)
LIB_SRCS    := $(filter-out src/main.c src/bootloader.c,$(wildcard src/*.c src/hal/*.c src/board/*.c))
LIB_OBJS    := $(patsubst %.c,$(OBJ_DIR)/%.rel,$(LIB_SRCS))
HWTESTS     := $(basename $(notdir $(wildcard hwtest/*.c)))
HWTEST_HEXS := $(HWTESTS:%=$(OUT_DIR)/%-$(BOARD).hex)
# hwtest images don't use the phone link, the art generator or the settings:
# leaving those modules out also leaves their internal RAM to the tests.
HW_LIB_OBJS := $(filter-out $(addprefix $(OBJ_DIR)/src/,xfer.rel ntag.rel art.rel),$(LIB_OBJS))
TOOL        := $(PYTHON) tools/cc2510_flash.py -p $(PORT)

PREVIEW_SRCS := tools/preview.c src/art.c src/gfx.c src/font_data.c src/font.c

.PHONY: all bootloader app firmware hwtest flash erase ntag-unlock diag preview compile_commands clean
# Empty on purpose: mark every target secondary so make never deletes the
# intermediates (.rel objects, .ihx images) - they are reused by the app,
# hwtest and firmware targets and cached for the next run.
.SECONDARY:

all: firmware

bootloader: $(OUT_DIR)/bootloader-$(BOARD).hex
app: $(OUT_DIR)/app-ota-$(BOARD).hex $(OUT_DIR)/app-ota-$(BOARD).bin
firmware: bootloader app $(OUT_DIR)/firmware-$(BOARD).hex
hwtest: $(HWTEST_HEXS)

# Intel HEX ends in an EOF record, :00000001FF (0 data bytes, type 01).
# Drop the bootloader's so the app's records follow it in the merged file;
# packihx writes a fresh EOF at the end.
HEX_EOF := :00000001FF

$(OUT_DIR)/firmware-$(BOARD).hex: $(OUT_DIR)/bootloader-$(BOARD).ihx $(OUT_DIR)/app-ota-$(BOARD).ihx
	@{ grep -v '^$(HEX_EOF)' $(OUT_DIR)/bootloader-$(BOARD).ihx; cat $(OUT_DIR)/app-ota-$(BOARD).ihx; } | $(PACKIHX) > $@
	@echo "wrote $@"

$(OUT_DIR)/app-ota-$(BOARD).bin: $(OUT_DIR)/app-ota-$(BOARD).hex
	$(SDOBJCOPY) -I ihex -O binary --gap-fill 0xFF $< $@

$(OUT_DIR)/%-$(BOARD).hex: $(OUT_DIR)/%-$(BOARD).ihx
	$(PACKIHX) $< > $@
	@grep -E "EXTERNAL RAM|ROM/EPROM" $(OUT_DIR)/$*-$(BOARD).mem

$(OUT_DIR)/bootloader-$(BOARD).ihx: $(OBJ_DIR)/src/bootloader.rel
	@mkdir -p $(dir $@)
	$(SDCC) $(CFLAGS) $(BOOT_LDFLAGS) -o $@ $^

$(OUT_DIR)/app-ota-$(BOARD).ihx: $(OBJ_DIR)/src/main.rel $(LIB_OBJS)
	@mkdir -p $(dir $@)
	$(SDCC) $(CFLAGS) $(APP_LDFLAGS) -o $@ $^

$(OUT_DIR)/%-$(BOARD).ihx: $(OBJ_DIR)/hwtest/%.rel $(HW_LIB_OBJS)
	@mkdir -p $(dir $@)
	$(SDCC) $(CFLAGS) $(HWTEST_LDFLAGS) -o $@ $^

# Every object depends on every header: the project is small enough.
$(OBJ_DIR)/%.rel: %.c $(HDRS)
	@mkdir -p $(dir $@)
	$(SDCC) $(CFLAGS) -c $< -o $@

flash: $(FILE)
	$(TOOL) write $< --run

erase:
	$(TOOL) erase
	$(TOOL) ntag-unlock

ntag-unlock:
	$(TOOL) ntag-unlock

diag:
	$(TOOL) diag

$(OUT_DIR)/preview-$(BOARD): $(PREVIEW_SRCS) $(HDRS)
	@mkdir -p $(OUT_DIR)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(PREVIEW_SRCS)

preview: $(OUT_DIR)/preview-$(BOARD) $(TEXT)
	$(OUT_DIR)/preview-$(BOARD) $(OUT_DIR)/preview-$(BOARD).ppm $(if $(ROT),--rot $(ROT)) < $(TEXT)
	@echo "wrote $(OUT_DIR)/preview-$(BOARD).ppm"

compile_commands:
	$(PYTHON) tools/gen_compile_commands.py --sdcc "$(SDCC)" --define "$(BOARD_DEFINE_$(BOARD))"

clean:
	rm -rf build
