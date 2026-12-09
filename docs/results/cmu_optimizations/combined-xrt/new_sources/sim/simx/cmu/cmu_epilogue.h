#pragma once
#include <VX_config.h>
#include <array>
#include <cstdint>

namespace vortex {
class CmuEpilogue {
  static_assert(!VX_CFG_CMU_EPILOGUE_ENABLED ||
                (VX_CFG_CMU_TILE_N == 64 && VX_CFG_CMU_TILE_K == 64),
                "CMU epilogue requires 64-wide tiles");
public:
  struct Inputs {
    bool command_valid = false, slot = false;
    uint32_t m = 0, acc = 0, stride = 0, tag = 0;
    uint64_t dst = 0;
    bool done_ready = false, acc_ready = false, operand_ready = false, mem_ready = false;
    std::array<uint32_t, 16> acc_data{};
  };
  struct Outputs {
    bool command_ready, done_valid, busy, acc_valid, operand_valid, operand_last, mem_valid;
    uint32_t tag, acc_row, operand_addr;
    uint64_t mem_addr;
    std::array<uint32_t, 8> operand_data;
    std::array<uint32_t, 16> mem_data;
  };
  static uint16_t relu_half(uint32_t bits) {
    const uint32_t mag = bits & 0x7fffffff;
    if ((bits >> 31) || mag > 0x7f800000 || mag < 0x33000000) {
      return 0;
    }
    if (mag >= 0x38800000 && mag < 0x47800000) {
      return (mag + 0xfff + ((mag >> 13) & 1) - 0x38000000) >> 13;
    }
    if (mag < 0x38800000) {
      const uint32_t mantissa = (mag & 0x7fffff) | 0x800000;
      const uint32_t shift = 126 - (mag >> 23);
      return (mantissa + ((1u << (shift - 1)) - 1) + ((mantissa >> shift) & 1)) >> shift;
    }
    return 0x7c00;
  }
  Outputs outputs() const {
    return {state_ == Idle, state_ == Done, state_ != Idle, state_ == Read,
            state_ == Operand, index_ == rows_ - 1, state_ == Memory,
            tag_, (base_ + index_) & 511u,
            uint32_t(slot_) * (VX_CFG_CMU_SPAD_SIZE / 64) + index_,
            dst_ + (index_ >> 2) * stride_ + ((index_ >> 1) & 1), beat_, line_};
  }
  void tick(const Inputs& in, bool reset) {
    if (reset) {
      *this = CmuEpilogue{};
      return;
    }
    switch (state_) {
    case Idle:
      if (in.command_valid) {
        slot_ = in.slot; rows_ = in.m * 4; index_ = 0; base_ = in.acc;
        tag_ = in.tag; dst_ = in.dst >> 6; stride_ = in.stride >> 6;
        state_ = Read;
      }
      break;
    case Read:
      if (in.acc_ready) {
        state_ = Capture;
      }
      break;
    case Capture:
      for (uint32_t i = 0; i < 8; ++i) {
        beat_[i] = uint32_t(relu_half(in.acc_data[i*2]))
                 | (uint32_t(relu_half(in.acc_data[i*2+1])) << 16);
        line_[(index_ & 1)*8+i] = beat_[i];
      }
      state_ = Operand;
      break;
    case Operand:
      if (in.operand_ready) {
        if (index_ & 1) {
          state_ = Memory;
        } else {
          ++index_; state_ = Read;
        }
      }
      break;
    case Memory:
      if (in.mem_ready) {
        if (index_ == rows_ - 1) {
          state_ = Done;
        } else {
          ++index_; state_ = Read;
        }
      }
      break;
    case Done:
      if (in.done_ready) {
        state_ = Idle;
      }
      break;
    }
  }
private:
  enum State { Idle, Read, Capture, Operand, Memory, Done } state_ = Idle;
  bool slot_ = false;
  uint32_t rows_ = 0, index_ = 0, base_ = 0, tag_ = 0;
  uint64_t dst_ = 0, stride_ = 0;
  std::array<uint32_t, 8> beat_{};
  std::array<uint32_t, 16> line_{};
};
}
