#include "cmu_sequencer.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace vortex {

CmuSequencerModel::CmuSequencerModel(const CmuSequenceConfig& c) : config_(c) {
  const uint64_t nc = c.tile_n / 16, kc = c.tile_k / 16, banks = c.spad_size / 128;
  if (VX_CFG_CMU_DIM != 16 || VX_CFG_CMU_SPAD_BANKS != 4
      || c.queue_depth < 2 || (c.queue_depth & (c.queue_depth - 1))
      || !c.tile_m || c.tile_m > 65535 || !nc || !kc || c.tile_n % 16 || c.tile_k % 16
      || nc * kc > 256 || !banks || (banks & (banks - 1)) || c.spad_size % 128
      || c.tile_m * kc > banks || c.tile_k * nc > banks
      || c.acc_size % 64 || c.tile_m * nc > c.acc_size / 64) {
    throw std::invalid_argument("invalid CMU sequencer geometry");
  }
  finished_.resize(nc * kc);
}

uint32_t CmuSequencerModel::validate(const CmuWork& c) const {
  const uint64_t nc = config_.tile_n / 16;
  if (c.opcode != VX_CMU_OP_COMPUTE && c.opcode != VX_CMU_OP_STORE) {
    return VX_CMU_ERR_OPCODE;
  }
  const uint64_t end_row = uint64_t(c.acc_addr) + (uint64_t(c.m) - 1) * nc
      + (c.opcode == VX_CMU_OP_COMPUTE ? nc : c.n_chunks);
  if (!c.m || c.m > config_.tile_m || end_row > config_.acc_size / 64) {
    return VX_CMU_ERR_ARGUMENT;
  }
  if (c.opcode == VX_CMU_OP_COMPUTE) {
    return c.slot < 2 ? VX_CMU_OK : VX_CMU_ERR_ARGUMENT;
  }
  const uint64_t extent = uint64_t(c.m - 1) * c.dst_stride + uint64_t(c.n_chunks) * 64;
  if (!c.n_chunks || c.n_chunks > nc || (c.dst_addr % 64) || (c.dst_stride % 64)
      || c.dst_stride < uint64_t(c.n_chunks) * 64
      || extent - 1 > std::numeric_limits<uint64_t>::max() - c.dst_addr) {
    return VX_CMU_ERR_ARGUMENT;
  }
  return VX_CMU_OK;
}

CmuSequencerModel::Outputs CmuSequencerModel::outputs() const {
  Outputs out;
  out.command_ready = queue_.size() < config_.queue_depth;
  out.busy = !queue_.empty() || state_ != State::Idle;
  out.protocol_error = protocol_error_;
  out.slot_acquire_valid = state_ == State::Acquire;
  out.slot_acquire_id = active_.slot & 1;
  out.slot_acquire_m = active_.m;
  out.slot_release_valid = state_ == State::Compute && issued_ == finished_.size()
      && std::all_of(finished_.begin(), finished_.end(), [](bool done) { return done; });
  out.slot_release_id = active_.slot & 1;
  const uint32_t nc = config_.tile_n / 16, kc = config_.tile_k / 16;
  const uint32_t bank_rows = config_.spad_size / 128;
  const uint32_t kb = issued_ / nc, nb = issued_ % nc;
  out.block_valid = state_ == State::Compute && issued_ < finished_.size();
  out.block = {active_.slot * 2 * bank_rows + kb, kc,
      active_.slot * 2 * bank_rows + bank_rows + kb * 16 * nc + nb, nc,
      active_.acc_addr + nb, nc, active_.m, (generation_ << 8) | (issued_ & 0xff),
      active_.accumulate || kb != 0};
  out.store_valid = state_ == State::Store;
  out.store = {active_.acc_addr, nc, active_.m, active_.n_chunks,
      active_.dst_addr, active_.dst_stride, generation_ << 8};
  out.completion_valid = state_ == State::Complete;
  out.completion_core = active_.core;
  out.completion_tag = active_.tag;
  out.completion_error = error_;
  return out;
}

void CmuSequencerModel::tick(const Inputs& in) {
  if (in.reset) {
    queue_.clear();
    active_ = {};
    state_ = State::Idle;
    issued_ = generation_ = error_ = 0;
    std::fill(finished_.begin(), finished_.end(), false);
    protocol_error_ = false;
    return;
  }
  const auto before = outputs();
  const auto index = in.block_done_tag & 0xff;
  const bool valid_block_done = state_ == State::Compute
      && (in.block_done_tag >> 8) == generation_ && index < issued_ && !finished_.at(index);
  const bool valid_store_done = state_ == State::StoreWait && in.store_done_tag == before.store.tag;
  if (in.block_done_valid) {
    if (valid_block_done) {
      finished_.at(index) = true;
    } else {
      protocol_error_ = true;
    }
  }
  if (in.store_done_valid && !valid_store_done) {
    protocol_error_ = true;
  }
  switch (state_) {
  case State::Idle:
    if (!queue_.empty()) {
      active_ = queue_.front();
      queue_.pop_front();
      error_ = validate(active_);
      issued_ = 0;
      std::fill(finished_.begin(), finished_.end(), false);
      generation_ = (generation_ + 1) & 0xffffff;
      state_ = error_ ? State::Complete
          : active_.opcode == VX_CMU_OP_COMPUTE ? State::Acquire : State::Store;
    }
    break;
  case State::Acquire:
    if (in.slot_acquire_ready) {
      state_ = State::Compute;
    }
    break;
  case State::Compute:
    if (before.block_valid && in.block_ready) {
      ++issued_;
    }
    if (before.slot_release_valid) {
      state_ = State::Complete;
    }
    break;
  case State::Store:
    if (in.store_ready) {
      state_ = State::StoreWait;
    }
    break;
  case State::StoreWait:
    if (in.store_done_valid && valid_store_done) {
      state_ = State::Complete;
    }
    break;
  case State::Complete:
    if (in.completion_ready) {
      state_ = State::Idle;
    }
    break;
  }
  if (in.command_valid && before.command_ready) {
    queue_.push_back(in.command);
  }
}

}
