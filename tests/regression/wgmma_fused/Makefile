ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

CONFIGS := $(if $(findstring -DVX_CFG_EXT_TCU_ENABLE,$(CONFIGS)),$(CONFIGS),$(CONFIGS) -DVX_CFG_EXT_TCU_ENABLE)
CONFIGS += -DFUSED_WGMMA -DVX_CFG_EXT_DXA_ENABLE -DVX_CFG_TCU_WGMMA_ENABLE
PROJECT := wgmma_fused
SRC_DIR := $(VORTEX_HOME)/tests/regression/$(PROJECT)
SHARED_DIR := $(VORTEX_HOME)/tests/regression/cmu_fused
SRCS := $(SHARED_DIR)/main.cpp
VX_SRCS := $(SRC_DIR)/kernel.cpp
HDRS := $(SHARED_DIR)/common.h
HDRS += $(SRC_DIR)/layout.h
VX_HDRS := $(HDRS) $(SHARED_DIR)/activation.h
CXXFLAGS += -I$(SRC_DIR)
VX_CFLAGS += -I$(SHARED_DIR) -I$(SRC_DIR)
OPTS ?= -m16 -k64
KERNEL_LIB := vortex2

include ../common.mk
