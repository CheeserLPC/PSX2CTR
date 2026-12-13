# Example per-game Makefile consuming PSX2CTR as a submodule.
#
# Supports both the N3DS 3-way split build (BUILD_MODE=runner | payload | hooks)
# and the standalone monolithic build (BUILD_MODE=monolithic, default).
#
# Copyrighted inputs/outputs (discs/, assets/, src/, build-3ds/) should live
# outside git in TESTING_DIR (override with `make TESTING_DIR=.` for an
# in-tree git-ignored workspace).
TESTING_DIR     ?= ../MyGame-PSX2CTR-Testing
SDK_DIR         ?= external/PSX2CTR
BUILD_MODE      ?= monolithic

TARGET_NAME     := my_ps1_game
APP_TITLE       := My PS1 Game
APP_DESCRIPTION := A PSX2CTR Static Recompilation
APP_AUTHOR      := YourName

GAME_HOOKS      := game_hooks.c
BUILD_DIR       ?= $(TESTING_DIR)/build-3ds
RECOMP_DIR      ?= $(TESTING_DIR)/src/recomp
OVL_DIR         ?= $(TESTING_DIR)/src/recomp/overlays
EXE_SRC         ?= $(TESTING_DIR)/assets/disc1/SLUS_000.00

# Optional tuning / multi-EXE / split-overlay / debug knobs:
# HOT_OVERLAYS      := ovl_heavy1 ovl_heavy2
# FAST_R32_UNITS    := recomp_01 recomp_06
# EXTRA_RECOMP_DIRS := $(TESTING_DIR)/src/recomp_disc2
# EXTRA_OVL_DIRS    := $(TESTING_DIR)/src/recomp_disc2/overlays
# EXTRA_EXE_SRCS    := $(TESTING_DIR)/assets/disc2/SLUS_000.01
# DEBUG_LOG         := 1
#
# ifneq ($(filter payload hooks,$(BUILD_MODE)),)
#   GAME_CFLAGS     += -DP2C_OVL_LOAD_ADDR=0x800C0000u
# endif

include $(SDK_DIR)/platform/3ds/core.mk
