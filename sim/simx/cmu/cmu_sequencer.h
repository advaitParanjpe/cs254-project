#pragma once

#include <cstdint>
#include <deque>
#include <vector>
#include <VX_config.h>
#include <VX_types.h>

namespace vortex {

struct CmuSequenceConfig {
  uint32_t queue_depth = VX_CFG_CMU_SEQ_QUEUE_DEPTH;
  uint32_t tile_m = VX_CFG_CMU_TILE_M;
  uint32_t tile_n = VX_CFG_CMU_TILE_N;
  uint32_t tile_k = VX_CFG_CMU_TILE_K;
  uint32_t spad_size = VX_CFG_CMU_SPAD_SIZE;
  uint32_t acc_size = VX_CFG_CMU_ACC_SIZE;
};

struct CmuWork {
  uint32_t opcode = VX_CMU_OP_COMPUTE;
  uint32_t core = 0;
  uint32_t tag = 0;
  uint32_t slot = 0;
  uint32_t m = 1;
  uint32_t acc_addr = 0;
  bool accumulate = false;
  uint32_t n_chunks = 1;
  uint64_t dst_addr = 0;
  uint32_t dst_stride = 64;
};

struct CmuBlock {
  uint32_t a_addr = 0, a_stride = 0;
  uint32_t b_addr = 0, b_stride = 0;
  uint32_t acc_addr = 0, acc_stride = 0;
  uint32_t m = 0, tag = 0;
  bool accumulate = false;
};

struct CmuStore {
  uint32_t acc_addr = 0, acc_stride = 0;
  uint32_t m = 0, n_chunks = 0;
  uint64_t dst_addr = 0;
  uint32_t dst_stride = 0, tag = 0;
};

class CmuSequencerModel {
public:
  struct Inputs {
    bool reset = false;
    bool command_valid = false;
    CmuWork command{};
    bool slot_acquire_ready = false;
    bool block_ready = false;
    bool block_done_valid = false;
    uint32_t block_done_tag = 0;
    bool store_ready = false;
    bool store_done_valid = false;
    uint32_t store_done_tag = 0;
    bool completion_ready = false;
  };
  struct Outputs {
    bool command_ready = true;
    bool slot_acquire_valid = false;
    uint32_t slot_acquire_id = 0, slot_acquire_m = 0;
    bool slot_release_valid = false;
    uint32_t slot_release_id = 0;
    bool block_valid = false;
    CmuBlock block{};
    bool store_valid = false;
    CmuStore store{};
    bool completion_valid = false;
    uint32_t completion_core = 0, completion_tag = 0, completion_error = 0;
    bool busy = false;
    bool protocol_error = false;
  };

  explicit CmuSequencerModel(const CmuSequenceConfig& config = {});
  Outputs outputs() const;
  void tick(const Inputs& inputs);

private:
  enum class State { Idle, Acquire, Compute, Store, StoreWait, Complete };
  uint32_t validate(const CmuWork& command) const;
  CmuSequenceConfig config_;
  std::deque<CmuWork> queue_;
  CmuWork active_{};
  State state_ = State::Idle;
  uint32_t issued_ = 0, generation_ = 0, error_ = 0;
  std::vector<bool> finished_;
  bool protocol_error_ = false;
};

}
