# Nintendo 3DS build (devkitARM + libctru).  Normally run through:  python build.py --3ds
# generated/ must exist: it is created from your own disc and is never part of the repository.
ifeq ($(strip $(DEVKITARM)),)
$(error DEVKITARM is not set - use the devkitPro shell)
endif
TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

ROOT   := ..
B      ?= $(ROOT)/build/3ds
OUT    := $(B)/hmbtn

APP_TITLE       := Harvest Moon BTN
# the language of the bottom screen (3ds/lang/<language>.txt): build.py makes ui_text.h and ui_lang.mk from it
-include $(B)/ui_lang.mk
APP_DESCRIPTION ?= Native port - use your own copy of the game
APP_AUTHOR      := HMBTN-ReFarmed-3ds
# the cow, from the player's disc (make_art.py, run by build.py)
APP_ICON        := $(or $(wildcard $(B)/art/icon.png),$(CTRULIB)/default_icon.png)

ARCH   := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS := -std=gnu11 $(or $(OPT),-O2) -g -fno-strict-aliasing -fwrapv -mword-relocations -ffunction-sections $(ARCH) \
          $(EXTRA) -D__3DS__ -DHMBTN_VULKAN -DHMBTN_C3D -I. -I$(ROOT)/runtime -I$(ROOT)/generated -I$(CTRULIB)/include -I$(B)/obj
WRAPPED := spu_catch_up spu_run spu_write16 spu_read16 spu_dma_write spu_dma_read cdrom_audio_sample cdrom_read_event gpu_write_gp0 gpu_write_gp1 gpu_dma_write gpu_dma_read \
           gpu_read_data gpu_read_status gpu_vblank quick_bag_filter cheats_tick GSPGPU_FlushDataCache \
           C3D_UpdateUniforms gfxGetFramebuffer gspPresentBuffer gspSetEventCallback
ifneq ($(findstring GPU_PROFILE,$(EXTRA)),)
WRAPPED += gte_command mem_read32_slow
endif
WRAPPED += birthday_text_loaded gift_liked gift_sprite memcard_diary_menu pile_amount_input pile_amount_draw names_buttons
WRAPPED += oGF_FARM_800C3D70 f_80032B84 f_8001719C f_800225C4    # noon_3ds.c, ui_store.c: the game's own routines, called from other files
WRAP   := $(foreach f,$(WRAPPED),-Wl,--wrap=$(f))

GEN    := $(wildcard $(ROOT)/generated/*.c)
# replaced here: the window, threads, online co-op, the second farmer's window (gpu_view2*, gpu_band*: more copies of gpu.c)
SKIP   := platform_sdl.c gpu_view2% gpu_band% gpu_replay2.c gpu_replay3.c workers.c netplay.c texpack.c machine.c p2view.c
RT     := $(addprefix $(ROOT)/runtime/,$(filter-out $(SKIP),$(notdir $(wildcard $(ROOT)/runtime/*.c)))) $(wildcard *.c)
OBJS   := $(patsubst %.c,$(B)/obj/%.o,$(notdir $(GEN) $(RT))) $(B)/obj/psx.shbin.o
VPATH  := $(ROOT)/generated:$(ROOT)/runtime:.

.PHONY: all clean
all: $(OUT).3dsx

$(OUT).3dsx: $(OUT).elf $(OUT).smdh
	@3dsxtool $< $@ --smdh=$(OUT).smdh
	@echo built $@
$(OUT).smdh: $(APP_ICON) Makefile $(wildcard $(B)/ui_lang.mk)
	@smdhtool --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" "$(APP_AUTHOR)" $(APP_ICON) $@
$(OUT).elf: $(OBJS)
	@$(CC) -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections $(WRAP) -Wl,-Map,$(OUT).map $(OBJS) -L$(CTRULIB)/lib -lcitro3d -lctru -lm -o $@

# vertex shader -> object + header
$(B)/obj/psx.shbin.o: psx.v.pica
	@mkdir -p $(dir $@)
	@picasso -o $(B)/obj/psx.shbin $<
	@cd $(B)/obj && bin2s -H psx_shbin.h psx.shbin | $(CC) -x assembler-with-cpp $(ARCH) -c - -o psx.shbin.o
$(B)/obj/c3d_renderer.o: $(B)/obj/psx.shbin.o
# what runs for every command and corner of a picture
$(addprefix $(B)/obj/,gpu.o gpu_replay.o gpu_replayb.o edgefill.o c3d_renderer.o gpu_queue.o): OPT := -O3 -fomit-frame-pointer

# the bottom screen's text, made before anything is compiled
$(patsubst %.c,$(B)/obj/%.o,$(notdir $(RT))): | $(B)/obj/ui_text.h
$(B)/obj/ui_text.h:
	$(error $@ is missing: build with  python build.py --3ds  or run  python 3ds/lang/make_text.py en $(B))

# the recompiled code produces warnings by design
$(patsubst %.c,$(B)/obj/%.o,$(notdir $(GEN))): WARN := -w
$(patsubst %.c,$(B)/obj/%.o,$(notdir $(RT))):  WARN := -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -Wno-format -Wno-format-truncation -Wno-incompatible-pointer-types -Wno-misleading-indentation
$(B)/obj/main.o: WARN += -include crt_params.h    # main.c only includes it in Vulkan builds
$(B)/obj/%.o: %.c Makefile
	@mkdir -p $(dir $@)
	@echo $(notdir $<)
	@$(CC) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

clean:
	@rm -rf $(B)
-include $(OBJS:.o=.d)
