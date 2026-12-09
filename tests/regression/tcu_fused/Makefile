ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

CONFIGS := $(if $(findstring -DVX_CFG_EXT_TCU_ENABLE,$(CONFIGS)),$(CONFIGS),$(CONFIGS) -DVX_CFG_EXT_TCU_ENABLE)
CONFIGS += -DFUSED_TCU
PROJECT := tcu_fused
SRC_DIR := $(VORTEX_HOME)/tests/regression/$(PROJECT)
SHARED_DIR := $(VORTEX_HOME)/tests/regression/cmu_fused
SRCS := $(SHARED_DIR)/main.cpp
VX_SRCS := $(SRC_DIR)/kernel.cpp
HDRS := $(SHARED_DIR)/common.h
VX_HDRS := $(HDRS) $(SHARED_DIR)/activation.h
VX_CFLAGS += -I$(SHARED_DIR)
OPTS ?= -m16 -k64
KERNEL_LIB := vortex2

include ../common.mk
