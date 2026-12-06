# Socket CMU uses HardFloat independently of the scalar FPU selection.
ifneq ($(filter -DVX_CFG_EXT_CMU_ENABLE, $(XCONFIGS)),)
	RTL_INCLUDE += -I$(RTL_DIR)/cmu -I$(RTL_DIR)/tcu/bhf
	RTL_INCLUDE += -I$(THIRD_PARTY_DIR)/hardfloat/source -I$(THIRD_PARTY_DIR)/hardfloat/source/RISCV
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/bsg_hardfloat_pkg.sv
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/HardFloat_primitives.v
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/HardFloat_rawFN.v
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/fNToRecFN.v
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/recFNToFN.v
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/recFNToRecFN.v
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/mulAddRecFN.v
	CMU_RTL_SRCS += $(THIRD_PARTY_DIR)/hardfloat/source/addRecFN.v
	RTL_PRE_SRCS := $(RTL_PRE_SRCS) $(filter-out $(RTL_PRE_SRCS),$(CMU_RTL_SRCS))
endif
