ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk
PROJECT := cmu_write_window
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
MODEL_DIR := $(VORTEX_HOME)/sim/simx/cmu
RTL_DIR := $(VORTEX_HOME)/hw/rtl
CXXFLAGS := -I$(MODEL_DIR) -I$(ROOT_DIR)/sw
SRCS := $(SRC_DIR)/main.cpp
RTL_INCLUDE := -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/cmu
TOP := VX_cmu_write_window
include ../common.mk

$(DESTDIR)/$(PROJECT): $(MODEL_DIR)/cmu_write_window.h $(ROOT_DIR)/sw/VX_config.h
