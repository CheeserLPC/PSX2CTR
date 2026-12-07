# Example per-game Makefile consuming PSX2CTR as a submodule
SDK_DIR     := external/PSX2CTR
TARGET_NAME := my_ps1_game
GAME_HOOKS  := game_hooks.c
RECOMP_DIR  := src/recomp
OVL_DIR     := src/recomp/overlays
EXE_SRC     := assets/disc1/SLUS_000.00
BUILD_DIR   := build-3ds

# Optional multi-EXE / hot-overlay / debug settings:
# EXTRA_RECOMP_DIRS := src/recomp_disc2
# EXTRA_OVL_DIRS    := src/recomp_disc2/overlays
# EXTRA_EXE_SRCS    := assets/disc2/SLUS_000.01
# HOT_OVERLAYS      := ovl_heavy1 ovl_heavy2
# DEBUG_LOG         := 1

include $(SDK_DIR)/platform/3ds/core.mk
