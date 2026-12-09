ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := tx_arbiter
SRC_DIR := $(VORTEX_HOME)/tests/unittest/$(PROJECT)
SRCS := $(SRC_DIR)/main.cpp
CXXFLAGS := -I$(VORTEX_HOME)/sim/simx -I$(VORTEX_HOME)/sim/common
CXXFLAGS += -DVX_CFG_XLEN=$(XLEN) -DVX_CFG_XLEN_$(XLEN)
LDFLAGS := -pthread

CXXFLAGS += -std=c++17 -Wall -Wextra -Werror -O2 -DNDEBUG
CXXFLAGS += -I$(ROOT_DIR)/sw -I$(ROOT_DIR)/hw -I$(SW_COMMON_DIR)

all: $(PROJECT)

$(PROJECT): $(SRCS) $(VORTEX_HOME)/sim/simx/types.h
	$(CXX) $(CXXFLAGS) $(SRCS) $(LDFLAGS) -o $@

run: $(PROJECT)
	./$(PROJECT)

clean:
	rm -f $(PROJECT)
