ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := cmu_cwriter
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
MODEL_DIR := $(VORTEX_HOME)/sim/simx/cmu
RTL_DIR := $(VORTEX_HOME)/hw/rtl

CXXFLAGS := -I$(MODEL_DIR)

SRCS := $(SRC_DIR)/main.cpp $(MODEL_DIR)/cmu_cwriter.cpp

RTL_PKGS := $(RTL_DIR)/VX_gpu_pkg.sv
RTL_INCLUDE := -I$(SRC_DIR) -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/libs -I$(RTL_DIR)/cmu
RTL_INCLUDE += -I$(RTL_DIR)/interfaces -I$(RTL_DIR)/mem
TOP := VX_cmu_cwriter_top

include ../common.mk

$(DESTDIR)/$(PROJECT): $(MODEL_DIR)/cmu_cwriter.h $(ROOT_DIR)/hw/VX_config.vh
