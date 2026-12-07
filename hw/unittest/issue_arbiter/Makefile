ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := issue_arbiter
SRC_DIR := $(VORTEX_HOME)/hw/unittest/$(PROJECT)
MODEL_DIR := $(VORTEX_HOME)/sim/simx
RTL_DIR := $(VORTEX_HOME)/hw/rtl

CXXFLAGS := -I$(MODEL_DIR)
SRCS := $(SRC_DIR)/main.cpp
RTL_INCLUDE := -I$(ROOT_DIR)/hw -I$(RTL_DIR) -I$(RTL_DIR)/libs -I$(SRC_DIR)
TOP := VX_issue_arbiter_top

include ../common.mk

$(DESTDIR)/$(PROJECT): $(MODEL_DIR)/issue_arbiter.h
