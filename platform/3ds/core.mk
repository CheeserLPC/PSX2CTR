# Reusable New 3DS static-recompilation build rules for PSX2CTR.
#
# Include this file from a per-game Makefile after setting:
#   SDK_DIR         := path/to/PSX2CTR          (auto-detected if omitted)
#   TESTING_DIR     := ../MyGame-PSX2CTR-Testing (optional external asset/build workspace)
#   BUILD_MODE      := monolithic               (monolithic | runner | payload | hooks)
#   TARGET_NAME     := my_game                  (default: ps1_game)
#   APP_TITLE       := My PS1 Game              (optional SMDH title for monolithic .3dsx)
#   APP_DESCRIPTION := A PSX2CTR Recompilation  (optional SMDH description)
#   APP_AUTHOR      := YourName                 (optional SMDH author)
#   RECOMP_DIR      := src/recomp               (default: src/recomp)
#   OVL_DIR         := src/recomp/overlays      (optional; skipped if empty/missing)
#   EXE_SRC         := assets/disc1/SLUS_000.00 (optional primary PS-X EXE to embed/pack)
#   GAME_HOOKS      := game_hooks.c             (optional weak hook overrides)
#   GAME_SRCS       :=                          (optional additional game C files)
#   BUILD_DIR       := build-3ds                (default: build-3ds)
#
# Optional multi-EXE, tuning, split-payload & debug knobs:
#   EXTRA_RECOMP_DIRS := src/recomp_disc2
#   EXTRA_OVL_DIRS    := src/recomp_disc2/overlays
#   EXTRA_EXE_SRCS    := assets/disc2/SLUS_000.01
#   HOT_OVERLAYS      := ovl_heavy1 ovl_heavy2  (compile listed overlays with -O2 -DPS1_INLINE_MEM)
#   FAST_R32_UNITS    := recomp_01 recomp_06    (enable -DPS1_FAST_R32 on listed recomp units)
#   GAME_CFLAGS       += -DP2C_OVL_LOAD_ADDR=0x800C0000u  (fallback overlay base for split builds)
#   DEBUG_LOG         := 1                      (logs pal_3ds_log to sdmc:/.../log; auto-tracked)
#   RUNNER_VERSION    := 0.1.3-beta             (Universal Runner version string for OTA)
#   OTA_DEV_PUBKEY    := <64-hex>               (override baked-in Ed25519 OTA public key)
#   OTA_MANIFEST_URL  := https://...            (override Runner OTA manifest URL)

SDK_DIR     ?= $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))/../..
DEVKITPRO   ?= C:/devkitPro
ifeq ($(DEVKITPRO),/opt/devkitpro)
ifneq ($(wildcard C:/devkitPro),)
DEVKITPRO   := C:/devkitPro
endif
endif
DEVKITARM   := $(DEVKITPRO)/devkitARM
LIBCTRU     := $(DEVKITPRO)/libctru
PORTLIBS    := $(DEVKITPRO)/portlibs/3ds
TOOLS_BIN   := $(DEVKITPRO)/tools/bin
EXE_EXT     := $(if $(wildcard $(DEVKITARM)/bin/arm-none-eabi-gcc.exe),.exe,)

CC          := $(DEVKITARM)/bin/arm-none-eabi-gcc$(EXE_EXT)
CXX         := $(DEVKITARM)/bin/arm-none-eabi-g++$(EXE_EXT)
AS          := $(DEVKITARM)/bin/arm-none-eabi-gcc$(EXE_EXT)
NM          := $(DEVKITARM)/bin/arm-none-eabi-nm$(EXE_EXT)
READELF     := $(DEVKITARM)/bin/arm-none-eabi-readelf$(EXE_EXT)
3DSXTOOL    := $(TOOLS_BIN)/3dsxtool$(EXE_EXT)
SMDHTOOL    := $(TOOLS_BIN)/smdhtool$(EXE_EXT)
PICASSO     := $(TOOLS_BIN)/picasso$(EXE_EXT)
BIN2S       := $(TOOLS_BIN)/bin2s$(EXE_EXT)
PYTHON      ?= python

BUILD_MODE  ?= monolithic
TARGET_NAME ?= ps1_game
BUILD_DIR   ?= build-3ds
ifeq ($(BUILD_MODE),monolithic)
OBJ_DIR     := $(BUILD_DIR)/obj
else
OBJ_DIR     := $(BUILD_DIR)/obj-$(BUILD_MODE)
endif
RECOMP_DIR  ?= src/recomp
OVL_DIR     ?= $(RECOMP_DIR)/overlays
DEBUG_LOG   ?= 0

ARCH        := -march=armv6k -mtune=mpcore -mfpu=vfp -mfloat-abi=hard -marm
COMMON_DEF  := -D__3DS__ -DNEW3DS $(if $(filter 1,$(DEBUG_LOG)),-DDEBUG_LOG=1,)
RUNNER_VERSION   ?= 0.1.3-beta
OTA_DEV_PUBKEY   ?=
OTA_MANIFEST_URL ?=

# Track compile-time flag changes (e.g. toggling DEBUG_LOG=1/0) so runtime,
# PAL, loader, and game-hook objects rebuild automatically without stale objs.
BUILD_FLAGS_SIG  := DEBUG_LOG=$(DEBUG_LOG)|BUILD_MODE=$(BUILD_MODE)|RUNNER_VERSION=$(RUNNER_VERSION)|OTA_DEV_PUBKEY=$(OTA_DEV_PUBKEY)|OTA_MANIFEST_URL=$(OTA_MANIFEST_URL)
BUILD_FLAGS_FILE := $(OBJ_DIR)/.build_flags
ifeq ($(filter clean,$(MAKECMDGOALS)),)
$(shell mkdir -p "$(OBJ_DIR)"; printf '%s\n' '$(BUILD_FLAGS_SIG)' > "$(BUILD_FLAGS_FILE).tmp"; cmp -s "$(BUILD_FLAGS_FILE).tmp" "$(BUILD_FLAGS_FILE)" 2>/dev/null && rm -f "$(BUILD_FLAGS_FILE).tmp" || mv -f "$(BUILD_FLAGS_FILE).tmp" "$(BUILD_FLAGS_FILE)")
endif

ifeq ($(BUILD_MODE),runner)
COMMON_DEF  += -DPS1_SPLIT_RUNNER -DCURL_STATICLIB -DPAL_RUNNER_VERSION=\"$(RUNNER_VERSION)\"
ifneq ($(strip $(OTA_DEV_PUBKEY)),)
COMMON_DEF  += -DPAL_OTA_PUBKEY_HEX=\"$(OTA_DEV_PUBKEY)\"
endif
ifneq ($(strip $(OTA_MANIFEST_URL)),)
COMMON_DEF  += -DPAL_OTA_RUNNER_MANIFEST_URL=\"$(OTA_MANIFEST_URL)\"
endif
endif
ifneq ($(filter payload hooks,$(BUILD_MODE)),)
COMMON_DEF  += -DPS1_SPLIT_PAYLOAD -DP2C_GAME_ID=\"$(TARGET_NAME)\"
ifeq ($(BUILD_MODE),hooks)
COMMON_DEF  += -DPS1_SPLIT_HOOKS
endif
endif
INCLUDES    := -I$(SDK_DIR)/platform/3ds/include -I$(SDK_DIR)/runtime -I$(RECOMP_DIR) -I$(LIBCTRU)/include
ifeq ($(BUILD_MODE),runner)
INCLUDES    += -I$(PORTLIBS)/include
endif
ifneq ($(strip $(OVL_DIR)),)
ifneq ($(wildcard $(OVL_DIR)/*.h),)
INCLUDES    += -I$(OVL_DIR)
endif
endif
INCLUDES    += $(foreach d,$(EXTRA_RECOMP_DIRS) $(EXTRA_OVL_DIRS),-I$(d))
INCLUDES    += $(GAME_INCLUDES)

CFLAGS_BASE := $(ARCH) $(COMMON_DEF) -g -O2 -ffunction-sections -fdata-sections -MMD -MP $(INCLUDES) $(GAME_CFLAGS)
ifneq ($(filter payload hooks,$(BUILD_MODE)),)
CFLAGS_BASE += -fno-unwind-tables -fno-asynchronous-unwind-tables
endif
CFLAGS_GAME := $(CFLAGS_BASE) -std=gnu11 -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-label -fno-strict-aliasing
CFLAGS_PAL  := $(filter-out -O2,$(CFLAGS_BASE)) -O3 -std=gnu11 -Wall -Wextra

LDFLAGS     := $(ARCH) -specs=3dsx.specs -Wl,--wrap=main -Wl,--gc-sections $(GAME_LDFLAGS)
LIBS        := -L$(LIBCTRU)/lib -lcitro3d -lctru -lm
RUNNER_LIBS := -L$(PORTLIBS)/lib -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz $(LIBS)

LDFLAGS_P2C := $(ARCH) -nostartfiles -nostdlib -Wl,-T,$(SDK_DIR)/platform/3ds/payload.ld \
               -Wl,-q -Wl,--gc-sections -Wl,-e,ps1_game_module

RUNTIME_SRCS := $(wildcard $(SDK_DIR)/runtime/*.c)
PAL_SRCS     := $(wildcard $(SDK_DIR)/platform/3ds/src/*.c)
LOADER_C_SRCS := $(wildcard $(SDK_DIR)/platform/3ds/loader/*.c)
LOADER_S_SRCS := $(wildcard $(SDK_DIR)/platform/3ds/loader/*.s)
RECOMP_SRCS  := $(wildcard $(RECOMP_DIR)/*.c)
OVL_SRCS     := $(if $(strip $(OVL_DIR)),$(wildcard $(OVL_DIR)/*.c),)
GAME_C_SRCS  := $(strip $(GAME_HOOKS) $(GAME_SRCS))

RUNTIME_OBJS := $(patsubst $(SDK_DIR)/runtime/%.c,$(OBJ_DIR)/runtime/%.o,$(RUNTIME_SRCS))
PAL_OBJS     := $(patsubst $(SDK_DIR)/platform/3ds/src/%.c,$(OBJ_DIR)/pal/%.o,$(PAL_SRCS))
LOADER_OBJS  := $(patsubst $(SDK_DIR)/platform/3ds/loader/%.c,$(OBJ_DIR)/loader/%.o,$(LOADER_C_SRCS)) \
                $(patsubst $(SDK_DIR)/platform/3ds/loader/%.s,$(OBJ_DIR)/loader/%.o,$(LOADER_S_SRCS)) \
                $(OBJ_DIR)/p2c/ps1_module_host.o
P2C_CRT_OBJS := $(OBJ_DIR)/p2c/p2c_stubs.o $(OBJ_DIR)/p2c/p2c_payload_crt.o
RECOMP_OBJS  := $(patsubst $(RECOMP_DIR)/%.c,$(OBJ_DIR)/recomp/%.o,$(RECOMP_SRCS))
OVL_OBJS     := $(if $(OVL_SRCS),$(patsubst $(OVL_DIR)/%.c,$(OBJ_DIR)/overlays/%.o,$(OVL_SRCS)),)
SHADER_OBJ   := $(OBJ_DIR)/gen/vshader_shbin.o
CACERT_OBJ   := $(OBJ_DIR)/gen/cacert_pem.o

sanitize_tag = $(subst ..,up,$(subst /,_,$(subst \,_,$(subst :,_,$(1)))))

GAME_OBJS :=
define GAME_SRC_RULE
$(OBJ_DIR)/game/$(call sanitize_tag,$(1)).o: $(1) $(BUILD_FLAGS_FILE)
	@mkdir -p $$(dir $$@)
	$(CC) $$(filter-out -O2,$$(CFLAGS_GAME)) -O3 -c $$< -o $$@
GAME_OBJS += $(OBJ_DIR)/game/$(call sanitize_tag,$(1)).o
endef
$(foreach f,$(GAME_C_SRCS),$(eval $(call GAME_SRC_RULE,$(f))))

EXTRA_RECOMP_OBJS :=
define EXTRA_RECOMP_RULE
$(OBJ_DIR)/extra_recomp/$(call sanitize_tag,$(1))/%.o: $(1)/%.c
	@mkdir -p $$(dir $$@)
	$(CC) $$(filter-out -O2,$$(CFLAGS_GAME)) -O3 -DPS1_INLINE_MEM -c $$< -o $$@
EXTRA_RECOMP_OBJS += $(patsubst $(1)/%.c,$(OBJ_DIR)/extra_recomp/$(call sanitize_tag,$(1))/%.o,$(wildcard $(1)/*.c))
endef
$(foreach d,$(EXTRA_RECOMP_DIRS),$(eval $(call EXTRA_RECOMP_RULE,$(d))))

EXTRA_OVL_OBJS :=
define EXTRA_OVL_RULE
$(OBJ_DIR)/extra_ovl/$(call sanitize_tag,$(1))/%.o: $(1)/%.c
	@mkdir -p $$(dir $$@)
	$(CC) $$(filter-out -O2,$$(CFLAGS_GAME)) -Os -c $$< -o $$@
EXTRA_OVL_OBJS += $(patsubst $(1)/%.c,$(OBJ_DIR)/extra_ovl/$(call sanitize_tag,$(1))/%.o,$(wildcard $(1)/*.c))
endef
$(foreach d,$(EXTRA_OVL_DIRS),$(eval $(call EXTRA_OVL_RULE,$(d))))

EXE_OBJ :=
ifneq ($(strip $(EXE_SRC)),)
ifneq ($(wildcard $(EXE_SRC)),)
EXE_OBJ := $(OBJ_DIR)/gen/boot_exe.o
$(EXE_OBJ): $(EXE_SRC)
	@mkdir -p $(dir $@)
	$(BIN2S) $< > $(BUILD_DIR)/boot_exe.s
	@SYM=$$(sed -n 's/^[[:space:]]*\.global[[:space:]]\+\([A-Za-z0-9_]*\)_end[[:space:]]*$$/\1/p' $(BUILD_DIR)/boot_exe.s | head -n1); \
	if [ -n "$$SYM" ] && [ "$$SYM" != "ps1_boot_exe" ]; then \
		printf '\n.global ps1_boot_exe\n.set ps1_boot_exe, %s\n.global ps1_boot_exe_end\n.set ps1_boot_exe_end, %s_end\n' "$$SYM" "$$SYM" >> $(BUILD_DIR)/boot_exe.s; \
	fi
	$(AS) $(ARCH) -c $(BUILD_DIR)/boot_exe.s -o $@
endif
endif

EXTRA_EXE_OBJS :=
define EXTRA_EXE_RULE
$(OBJ_DIR)/gen/extra_exe_$(call sanitize_tag,$(1)).o: $(1)
	@mkdir -p $$(dir $$@)
	$(BIN2S) $$< > $(BUILD_DIR)/extra_exe_$(call sanitize_tag,$(1)).s
	$(AS) $$(ARCH) -c $(BUILD_DIR)/extra_exe_$(call sanitize_tag,$(1)).s -o $$@
EXTRA_EXE_OBJS += $(OBJ_DIR)/gen/extra_exe_$(call sanitize_tag,$(1)).o
endef
$(foreach f,$(EXTRA_EXE_SRCS),$(if $(wildcard $(f)),$(eval $(call EXTRA_EXE_RULE,$(f)))))

ALL_OBJS     := $(RUNTIME_OBJS) $(PAL_OBJS) $(GAME_OBJS) $(RECOMP_OBJS) $(OVL_OBJS) $(EXTRA_RECOMP_OBJS) $(EXTRA_OVL_OBJS) $(SHADER_OBJ) $(EXE_OBJ) $(EXTRA_EXE_OBJS)
RUNNER_OBJS  := $(RUNTIME_OBJS) $(PAL_OBJS) $(LOADER_OBJS) $(SHADER_OBJ) $(CACERT_OBJ)
PAYLOAD_OBJS := $(RECOMP_OBJS) $(OVL_OBJS) $(EXTRA_RECOMP_OBJS) $(EXTRA_OVL_OBJS) $(OBJ_DIR)/p2c/ps1_module_payload.o $(P2C_CRT_OBJS)
HOOKS_OBJS   := $(GAME_OBJS) $(OBJ_DIR)/p2c/ps1_module_hooks.o $(P2C_CRT_OBJS)

DEPS         := $(RUNTIME_OBJS:.o=.d) $(PAL_OBJS:.o=.d) $(GAME_OBJS:.o=.d) $(RECOMP_OBJS:.o=.d) $(OVL_OBJS:.o=.d) $(EXTRA_RECOMP_OBJS:.o=.d) $(EXTRA_OVL_OBJS:.o=.d)

TARGET_ELF   := $(BUILD_DIR)/$(TARGET_NAME).elf
TARGET_3DSX  := $(BUILD_DIR)/$(TARGET_NAME).3dsx
TARGET_SMDH  := $(BUILD_DIR)/$(TARGET_NAME).smdh
APP_ICON     ?= $(LIBCTRU)/default_icon.png

RUNNER_ELF   := $(BUILD_DIR)/runner.elf
RUNNER_3DSX  := $(BUILD_DIR)/runner.3dsx
RUNNER_SMDH  := $(BUILD_DIR)/runner.smdh
RUNNER_CIA   := $(BUILD_DIR)/runner.cia

P2C_SDMC_DIR := $(BUILD_DIR)/sdmc/psx2ctr/$(TARGET_NAME)
PAYLOAD_ELF  := $(BUILD_DIR)/$(TARGET_NAME)_payload.elf
PAYLOAD_P2C  := $(P2C_SDMC_DIR)/game.p2c
HOOKS_ELF    := $(BUILD_DIR)/$(TARGET_NAME)_hooks.elf
HOOKS_P2C    := $(P2C_SDMC_DIR)/hooks.p2c

MAKEROM_BIN    ?= $(firstword $(wildcard $(MAKEROM) $(TESTING_DIR)/tools/makerom$(EXE_EXT) $(TOOLS_BIN)/makerom$(EXE_EXT)))
BANNERTOOL_BIN ?= $(firstword $(wildcard $(BANNERTOOL) $(TESTING_DIR)/tools/bannertool$(EXE_EXT) $(TOOLS_BIN)/bannertool$(EXE_EXT)))

# Post-link guard for .p2c ELFs: forbid strong undefined symbols and TLS/init_array
define P2C_GUARD_ELF
	@UNDEF=$$($(NM) -u $(1) | grep -E '^[[:space:]]*U ' || true); \
	if [ -n "$$UNDEF" ]; then \
		echo "ERROR: Strong undefined symbols in $(1):"; echo "$$UNDEF"; exit 1; \
	fi
	@TLS=$$($(READELF) -S $(1) | grep -E '\.(tdata|tbss|init_array)[[:space:]]' | awk '{if ($$6 != "000000") print}' || true); \
	if [ -n "$$TLS" ]; then \
		echo "ERROR: Forbidden TLS/init_array section in $(1):"; echo "$$TLS"; exit 1; \
	fi
endef

.DEFAULT_GOAL := all
.PHONY: all elf clean pal_objs runner payload hooks

ifeq ($(BUILD_MODE),runner)
all: $(RUNNER_3DSX) $(if $(and $(MAKEROM_BIN),$(BANNERTOOL_BIN)),$(RUNNER_CIA),)
else ifeq ($(BUILD_MODE),payload)
all: $(PAYLOAD_P2C)
else ifeq ($(BUILD_MODE),hooks)
all: $(HOOKS_P2C)
else
all: $(TARGET_3DSX)
endif

elf: $(TARGET_ELF)

pal_objs: $(PAL_OBJS) $(SHADER_OBJ)

# --- Universal Runner targets (BUILD_MODE=runner) ---

$(RUNNER_ELF): $(RUNNER_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(RUNNER_OBJS) $(LDFLAGS) $(RUNNER_LIBS) -o $@

$(RUNNER_SMDH):
	@mkdir -p $(dir $@)
	$(SMDHTOOL) --create "PSX2CTR" "PSX2CTR Universal Runner" "PSX2CTR" "$(APP_ICON)" $@

$(RUNNER_3DSX): $(RUNNER_ELF) $(RUNNER_SMDH)
	$(3DSXTOOL) $< $@ --smdh=$(RUNNER_SMDH)

$(RUNNER_CIA): $(RUNNER_ELF) $(SDK_DIR)/platform/3ds/runner.rsf $(SDK_DIR)/tools/make_cia.py
	MAKEROM="$(MAKEROM_BIN)" BANNERTOOL="$(BANNERTOOL_BIN)" $(PYTHON) $(SDK_DIR)/tools/make_cia.py \
		--elf $(RUNNER_ELF) --rsf $(SDK_DIR)/platform/3ds/runner.rsf --out $@ \
		--short-title "PSX2CTR" --long-title "PSX2CTR Universal Runner" \
		--publisher "PSX2CTR" --icon-label "PSX"

# --- Game Payload targets (BUILD_MODE=payload) ---

P2C_EXE_FLAGS := $(if $(wildcard $(EXE_SRC)),--exe 1:$(EXE_SRC),)

$(PAYLOAD_ELF): $(PAYLOAD_OBJS) $(SDK_DIR)/platform/3ds/payload.ld
	@mkdir -p $(dir $@)
	$(CC) $(PAYLOAD_OBJS) $(LDFLAGS_P2C) -lgcc -o $@
	$(call P2C_GUARD_ELF,$@)

$(PAYLOAD_P2C): $(PAYLOAD_ELF) $(SDK_DIR)/tools/p2c_pack.py $(wildcard $(EXE_SRC))
	@mkdir -p $(dir $@)
	$(PYTHON) $(SDK_DIR)/tools/p2c_pack.py $(PAYLOAD_ELF) $@ --game-id $(TARGET_NAME) --kind game $(P2C_EXE_FLAGS)

# --- Open-Source Hooks targets (BUILD_MODE=hooks) ---

$(HOOKS_ELF): $(HOOKS_OBJS) $(SDK_DIR)/platform/3ds/payload.ld
	@mkdir -p $(dir $@)
	$(CC) $(HOOKS_OBJS) $(LDFLAGS_P2C) -lgcc -o $@
	$(call P2C_GUARD_ELF,$@)

$(HOOKS_P2C): $(HOOKS_ELF) $(SDK_DIR)/tools/p2c_pack.py
	@mkdir -p $(dir $@)
	$(PYTHON) $(SDK_DIR)/tools/p2c_pack.py $(HOOKS_ELF) $@ --game-id $(TARGET_NAME) --kind hooks

# --- Split loader & P2C CRT compile rules ---

$(OBJ_DIR)/loader/%.o: $(SDK_DIR)/platform/3ds/loader/%.c $(BUILD_FLAGS_FILE)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_PAL) -c $< -o $@

$(OBJ_DIR)/loader/%.o: $(SDK_DIR)/platform/3ds/loader/%.s
	@mkdir -p $(dir $@)
	$(AS) $(ARCH) -c $< -o $@

$(OBJ_DIR)/p2c/ps1_module_host.o: $(SDK_DIR)/runtime/p2c/ps1_module_host.c $(BUILD_FLAGS_FILE)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_PAL) -c $< -o $@

$(OBJ_DIR)/p2c/ps1_module_payload.o: $(SDK_DIR)/runtime/p2c/ps1_module_payload.c $(BUILD_FLAGS_FILE)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GAME) -c $< -o $@

$(OBJ_DIR)/p2c/ps1_module_hooks.o: $(SDK_DIR)/runtime/p2c/ps1_module_hooks.c $(BUILD_FLAGS_FILE)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GAME) -c $< -o $@

$(OBJ_DIR)/p2c/p2c_stubs.o: $(SDK_DIR)/runtime/p2c/p2c_stubs.S $(SDK_DIR)/runtime/ps1_abi_imports.h
	@mkdir -p $(dir $@)
	$(AS) $(ARCH) $(INCLUDES) -c $< -o $@

$(OBJ_DIR)/p2c/p2c_payload_crt.o: $(SDK_DIR)/runtime/p2c/p2c_payload_crt.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GAME) -fno-builtin -c $< -o $@

ifneq ($(strip $(APP_TITLE)$(APP_DESCRIPTION)$(APP_AUTHOR)),)
APP_TITLE       ?= $(TARGET_NAME)
APP_DESCRIPTION ?= $(APP_TITLE)
APP_AUTHOR      ?= PSX2CTR

$(TARGET_SMDH):
	@mkdir -p $(dir $@)
	$(SMDHTOOL) --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" "$(APP_AUTHOR)" "$(APP_ICON)" $@

$(TARGET_3DSX): $(TARGET_ELF) $(TARGET_SMDH)
	$(3DSXTOOL) $< $@ --smdh=$(TARGET_SMDH)
else
$(TARGET_3DSX): $(TARGET_ELF)
	$(3DSXTOOL) $< $@
endif

$(TARGET_ELF): $(ALL_OBJS)
	$(CC) $(ALL_OBJS) $(LDFLAGS) $(LIBS) -o $@

$(OBJ_DIR)/runtime/%.o: $(SDK_DIR)/runtime/%.c $(BUILD_FLAGS_FILE)
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -O2,$(CFLAGS_GAME)) -O3 -c $< -o $@

$(OBJ_DIR)/pal/%.o: $(SDK_DIR)/platform/3ds/src/%.c $(BUILD_FLAGS_FILE)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_PAL) -c $< -o $@

$(OBJ_DIR)/recomp/%.o: $(RECOMP_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -O2,$(CFLAGS_GAME)) -O3 -DPS1_INLINE_MEM $(if $(filter $*,$(FAST_R32_UNITS)),-DPS1_FAST_R32,) -c $< -o $@

define HOT_OVL_RULE
$(OBJ_DIR)/overlays/$(1).o: $(OVL_DIR)/$(1).c
	@mkdir -p $$(dir $$@)
	$(CC) $$(filter-out -O2,$$(CFLAGS_GAME)) -O2 -DPS1_INLINE_MEM -c $$< -o $$@
endef
$(foreach o,$(HOT_OVERLAYS),$(eval $(call HOT_OVL_RULE,$(o))))

$(OBJ_DIR)/overlays/%.o: $(OVL_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -O2,$(CFLAGS_GAME)) -Os -c $< -o $@

$(SHADER_OBJ): $(SDK_DIR)/platform/3ds/shaders/vshader.v.pica
	@mkdir -p $(dir $@)
	$(PICASSO) -o $(BUILD_DIR)/vshader.shbin $<
	$(BIN2S) $(BUILD_DIR)/vshader.shbin > $(BUILD_DIR)/vshader_shbin.s
	$(AS) $(ARCH) -c $(BUILD_DIR)/vshader_shbin.s -o $@

$(CACERT_OBJ): $(SDK_DIR)/platform/3ds/certs/cacert.pem
	@mkdir -p $(dir $@)
	$(BIN2S) $< > $(BUILD_DIR)/cacert_pem.s
	$(AS) $(ARCH) -c $(BUILD_DIR)/cacert_pem.s -o $@

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
