ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := cmu_sequencer
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
MODEL_DIR := $(VORTEX_HOME)/sim/simx/cmu
RTL_DIR := $(VORTEX_HOME)/hw/rtl
QUEUE_DEPTH ?= 4
TILE_M ?= 128
TILE_N ?= 64
TILE_K ?= 64
SPAD_SIZE ?= 65536
ACC_SIZE ?= 32768

CXXFLAGS := -I$(MODEL_DIR) -I$(ROOT_DIR)/sw
CXXFLAGS += -DCMU_TEST_QUEUE_DEPTH=$(QUEUE_DEPTH) -DCMU_TEST_TILE_M=$(TILE_M)
CXXFLAGS += -DCMU_TEST_TILE_N=$(TILE_N) -DCMU_TEST_TILE_K=$(TILE_K)
CXXFLAGS += -DCMU_TEST_SPAD_SIZE=$(SPAD_SIZE) -DCMU_TEST_ACC_SIZE=$(ACC_SIZE)
SRCS := $(SRC_DIR)/main.cpp $(MODEL_DIR)/cmu_sequencer.cpp
PARAMS := -GQUEUE_DEPTH=$(QUEUE_DEPTH) -GTILE_M=$(TILE_M) -GTILE_N=$(TILE_N) -GTILE_K=$(TILE_K) -GSPAD_SIZE=$(SPAD_SIZE) -GACC_SIZE=$(ACC_SIZE)
RTL_INCLUDE := -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/cmu -I$(RTL_DIR)/libs
TOP := VX_cmu_sequencer

include ../common.mk

$(DESTDIR)/$(PROJECT): $(MODEL_DIR)/cmu_sequencer.h $(ROOT_DIR)/sw/VX_types.h $(ROOT_DIR)/sw/VX_config.h .parameters

.PHONY: FORCE
.parameters: FORCE
	@printf '%s\n' '$(PARAMS)' | cmp -s - $@ || printf '%s\n' '$(PARAMS)' > $@
