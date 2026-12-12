#pragma once
#include <array>
#include <cstdint>
#include <VX_config.h>

namespace vortex {

class CmuOperandIngressModel {
public:
  struct Config {
    uint32_t tile_m = VX_CFG_CMU_TILE_M;
    uint32_t tile_n = VX_CFG_CMU_TILE_N;
    uint32_t tile_k = VX_CFG_CMU_TILE_K;
    uint32_t spad_size = VX_CFG_CMU_SPAD_SIZE;
  };
  struct Inputs {
    bool reset = false;
    bool fill_valid = false, fill_slot = false;
    uint32_t fill_m = 0;
    bool dxa_valid = false;
    uint32_t dxa_addr = 0;
    std::array<uint32_t, 8> dxa_data{};
    uint32_t dxa_byteen = 0;
    bool dxa_last = false, write_ready = false;
    bool acquire_valid = false, acquire_slot = false;
    uint32_t acquire_m = 0;
    bool release_valid = false, release_slot = false;
  };
  struct Outputs {
    bool fill_ready = false, dxa_ready = false, write_valid = false;
    uint32_t write_addr = 0;
    std::array<uint32_t, 8> write_data{};
    uint32_t write_byteen = 0;
    bool acquire_ready = false;
    uint32_t slot_landed = 0, slot_busy = 0;
    bool protocol_error = false;
  };
  explicit CmuOperandIngressModel(const Config& config);
  Outputs outputs(const Inputs& inputs) const;
  void tick(const Inputs& inputs);
private:
  struct Slot {
    bool filling = false, locked = false, failed = false;
    std::array<bool, 2> landed{};
    std::array<uint32_t, 2> received{};
    uint32_t rows = 0;
  };
  bool bad_beat(const Inputs& inputs) const;
  Config config_;
  std::array<Slot, 2> slots_{};
  bool protocol_error_ = false;
};

}
