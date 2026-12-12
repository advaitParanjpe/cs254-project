ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := cmu_cmd
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
MODEL_DIR := $(VORTEX_HOME)/sim/simx/cmu
RTL_DIR := $(VORTEX_HOME)/hw/rtl
CLIENTS ?= 2

CXXFLAGS := -I$(MODEL_DIR) -I$(ROOT_DIR)/sw -DCMU_TEST_CLIENTS=$(CLIENTS)
SRCS := $(SRC_DIR)/main.cpp $(MODEL_DIR)/cmu_command.cpp
PARAMS := -GNUM_CLIENTS=$(CLIENTS)
RTL_INCLUDE := -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/cmu
TOP := VX_cmu_cmd

include ../common.mk

$(DESTDIR)/$(PROJECT): $(MODEL_DIR)/cmu_command.h $(ROOT_DIR)/sw/VX_types.h .clients

.PHONY: FORCE
.clients: FORCE
	@printf '%s\n' '$(CLIENTS)' | cmp -s - $@ || printf '%s\n' '$(CLIENTS)' > $@
