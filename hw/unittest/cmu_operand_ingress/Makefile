ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk
PROJECT := cmu_operand_ingress
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
MODEL_DIR := $(VORTEX_HOME)/sim/simx/cmu
RTL_DIR := $(VORTEX_HOME)/hw/rtl
CXXFLAGS := -I$(MODEL_DIR) -I$(ROOT_DIR)/sw
SRCS := $(SRC_DIR)/main.cpp $(MODEL_DIR)/cmu_operand_ingress.cpp
CONFIGS += -DVX_CFG_EXT_DXA_ENABLE -DVX_CFG_NUM_THREADS=8
RTL_PKGS := $(RTL_DIR)/VX_gpu_pkg.sv $(RTL_DIR)/dxa/VX_dxa_pkg.sv
RTL_INCLUDE := -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/cmu -I$(RTL_DIR)/libs
RTL_INCLUDE += -I$(RTL_DIR)/interfaces -I$(RTL_DIR)/mem -I$(RTL_DIR)/dxa -I$(SRC_DIR)
TOP := VX_cmu_operand_ingress_top
include ../common.mk
$(DESTDIR)/$(PROJECT): $(MODEL_DIR)/cmu_operand_ingress.h $(ROOT_DIR)/sw/VX_config.h $(ROOT_DIR)/sw/VX_types.h
