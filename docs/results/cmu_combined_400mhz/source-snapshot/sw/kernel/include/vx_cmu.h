#pragma once

#include <stdint.h>
#include <VX_types.h>

namespace vortex {
namespace cmu {

struct descriptor {
  uint32_t words[VX_CMU_DESC_WORDS] = {};
};

inline uint32_t read(uint32_t offset) {
  return *reinterpret_cast<volatile uint32_t*>(uintptr_t(VX_CMU_MMIO_BASE + offset));
}

inline void write(uint32_t offset, uint32_t value) {
  *reinterpret_cast<volatile uint32_t*>(uintptr_t(VX_CMU_MMIO_BASE + offset)) = value;
}

// One lane per core owns its staging registers until the doorbell is accepted.
inline uint32_t submit(uint32_t opcode, const descriptor& desc) {
  for (uint32_t i = 0; i < VX_CMU_DESC_WORDS; ++i) {
    write(VX_CMU_REG_DESC_BASE + i * 4, desc.words[i]);
  }
  write(VX_CMU_REG_DOORBELL, opcode);
  return read(VX_CMU_REG_SUBMIT_COUNT);
}

inline uint32_t wait(uint32_t target) {
  write(VX_CMU_REG_WAIT_COUNT, target);
  return read(VX_CMU_REG_WAIT_COUNT);
}

inline uint32_t prefetch(uint32_t slot, uint32_t rows) {
  write(VX_CMU_REG_PREFETCH, (slot << 16) | rows);
  return read(VX_CMU_REG_PREFETCH);
}

inline uint32_t fence() {
  descriptor desc;
  return wait(submit(VX_CMU_OP_FENCE, desc));
}

inline void* operand_address(uint32_t slot, bool operand_b) {
  return reinterpret_cast<void*>(uintptr_t(VX_CMU_DXA_BASE + (2 * slot + uint32_t(operand_b)) * 16384));
}

}
}
