ROOT_DIR := $(realpath ../../..)
include $(ROOT_DIR)/config.mk

PROJECT := memory_order
SRC_DIR := $(VORTEX_HOME)/tests/unittest/$(PROJECT)
SRCS := $(SRC_DIR)/main.cpp $(VORTEX_HOME)/sim/simx/mem/memory.cpp $(VORTEX_HOME)/sim/common/mem.cpp $(VORTEX_HOME)/sw/common/util.cpp
CXXFLAGS := -I$(VORTEX_HOME)/sim/simx -I$(VORTEX_HOME)/sim/simx/mem -I$(VORTEX_HOME)/sim/common
CXXFLAGS += -DVX_CFG_XLEN=$(XLEN) -DVX_CFG_XLEN_$(XLEN)
LDFLAGS := -pthread

CXXFLAGS += -std=c++17 -Wall -Wextra -Werror -O2 -DNDEBUG
CXXFLAGS += -I$(ROOT_DIR)/sw -I$(ROOT_DIR)/hw -I$(SW_COMMON_DIR)

all: $(PROJECT)

$(PROJECT): $(SRCS) $(VORTEX_HOME)/sim/simx/types.h $(VORTEX_HOME)/sim/simx/mem/memory.h
	$(CXX) $(CXXFLAGS) $(SRCS) $(LDFLAGS) -o $@

run: $(PROJECT)
	./$(PROJECT)

clean:
	rm -f $(PROJECT)
