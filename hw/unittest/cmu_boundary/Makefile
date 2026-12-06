ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := cmu_boundary
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
MODEL_DIR := $(VORTEX_HOME)/sim/simx/cmu
RTL_DIR := $(VORTEX_HOME)/hw/rtl
HF_DIR := $(THIRD_PARTY_DIR)/hardfloat/source

CXXFLAGS := -I$(MODEL_DIR) -I$(SW_COMMON_DIR) -I$(THIRD_PARTY_DIR)/softfloat/source/include
LDFLAGS += $(THIRD_PARTY_DIR)/softfloat/build/Linux-x86_64-GCC/softfloat.a

SRCS := $(SRC_DIR)/main.cpp $(MODEL_DIR)/cmu_pe.cpp $(MODEL_DIR)/cmu_array.cpp $(MODEL_DIR)/cmu_datapath.cpp
SRCS += $(MODEL_DIR)/cmu_cwriter.cpp
SRCS += $(SW_COMMON_DIR)/rvfloats.cpp $(SW_COMMON_DIR)/softfloat_ext.cpp

RTL_PKGS += $(RTL_DIR)/VX_gpu_pkg.sv
# HardFloat files that hold more than one module, so -y lookup cannot find them
RTL_PKGS += $(HF_DIR)/bsg_hardfloat_pkg.sv
RTL_PKGS += $(HF_DIR)/HardFloat_primitives.v
RTL_PKGS += $(HF_DIR)/HardFloat_rawFN.v
RTL_PKGS += $(HF_DIR)/fNToRecFN.v
RTL_PKGS += $(HF_DIR)/recFNToFN.v
RTL_PKGS += $(HF_DIR)/recFNToRecFN.v
RTL_PKGS += $(HF_DIR)/mulAddRecFN.v
RTL_PKGS += $(HF_DIR)/addRecFN.v
RTL_PKGS += $(RTL_DIR)/tcu/bhf/bsg_counting_leading_zeros.sv

RTL_INCLUDE := -I$(SRC_DIR) -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/libs -I$(RTL_DIR)/cmu -I$(HF_DIR) -I$(HF_DIR)/RISCV
RTL_INCLUDE += -I$(RTL_DIR)/interfaces -I$(RTL_DIR)/mem
TOP := VX_cmu_boundary_top

include ../common.mk

$(DESTDIR)/$(PROJECT): $(MODEL_DIR)/cmu_pe.h $(MODEL_DIR)/cmu_array.h $(MODEL_DIR)/cmu_datapath.h $(MODEL_DIR)/cmu_cwriter.h $(ROOT_DIR)/hw/VX_config.vh $(ROOT_DIR)/hw/VX_types.vh
