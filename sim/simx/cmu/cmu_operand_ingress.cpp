#include "cmu_operand_ingress.h"
#include <stdexcept>

namespace vortex {
CmuOperandIngressModel::CmuOperandIngressModel(const Config& c) : config_(c) {
  const uint64_t bank_rows = c.spad_size / 128;
  if (VX_CFG_CMU_DIM != 16 || VX_CFG_CMU_SPAD_BANKS != 4
      || !c.tile_m || c.tile_m > 65535 || !c.tile_n || !c.tile_k || c.tile_n % 16 || c.tile_k % 16
      || c.spad_size <= 128 || c.spad_size % 128 || (bank_rows & (bank_rows - 1))
      || uint64_t(c.tile_m) * (c.tile_k / 16) > bank_rows
      || uint64_t(c.tile_k) * (c.tile_n / 16) > bank_rows) {
    throw std::invalid_argument("invalid CMU ingress geometry");
  }
}

bool CmuOperandIngressModel::bad_beat(const Inputs& in) const {
  const uint32_t bank_rows = config_.spad_size / 128;
  if (in.dxa_addr >= bank_rows * 4) {
    return true;
  }
  const auto& slot = slots_.at(in.dxa_addr / (bank_rows * 2));
  if (!slot.filling || slot.locked || slot.failed) {
    return false;
  }
  const uint32_t operand = (in.dxa_addr / bank_rows) % 2;
  const uint32_t expected = operand ? config_.tile_k * config_.tile_n * 2 : slot.rows * config_.tile_k * 2;
  const uint32_t next = slot.received[operand] + __builtin_popcount(in.dxa_byteen);
  return slot.landed[operand] || !in.dxa_byteen || in.dxa_addr % bank_rows >= expected / 32
      || next > expected || in.dxa_last != (next == expected);
}

CmuOperandIngressModel::Outputs CmuOperandIngressModel::outputs(const Inputs& in) const {
  Outputs out;
  const auto& fill = slots_[in.fill_slot];
  const uint32_t bank_rows = config_.spad_size / 128;
  const auto& write = slots_[(in.dxa_addr / (bank_rows * 2)) % 2];
  const bool eligible = write.filling && !write.locked && !write.failed;
  const bool bad = bad_beat(in);
  out.fill_ready = !fill.filling && !fill.locked && !fill.failed;
  out.dxa_ready = bad || (eligible && in.write_ready);
  out.write_valid = in.dxa_valid && eligible && !bad;
  out.write_addr = in.dxa_addr % (bank_rows * 4);
  out.write_data = in.dxa_data;
  out.write_byteen = in.dxa_byteen;
  for (uint32_t s = 0; s < 2; ++s) {
    out.slot_landed |= uint32_t(slots_[s].landed[0] && slots_[s].landed[1] && !slots_[s].failed) << s;
    out.slot_busy |= uint32_t(slots_[s].locked) << s;
  }
  const auto& acquire = slots_[in.acquire_slot];
  out.acquire_ready = ((out.slot_landed >> in.acquire_slot) & 1) && acquire.filling && !acquire.locked
      && in.acquire_m != 0 && in.acquire_m <= acquire.rows;
  out.protocol_error = protocol_error_;
  return out;
}

void CmuOperandIngressModel::tick(const Inputs& in) {
  if (in.reset) {
    slots_ = {};
    protocol_error_ = false;
    return;
  }
  const auto before = outputs(in);
  if (in.fill_valid && before.fill_ready) {
    auto& slot = slots_[in.fill_slot];
    if (!in.fill_m || in.fill_m > config_.tile_m) {
      slot.failed = true;
      protocol_error_ = true;
    } else {
      slot.filling = true;
      slot.rows = in.fill_m;
      slot.landed = {};
      slot.received = {};
    }
  }
  // Use the pre-edge decision; fill allocation never bypasses into a write.
  if (in.dxa_valid && before.dxa_ready && !before.write_valid) {
    protocol_error_ = true;
    if (in.dxa_addr < config_.spad_size / 32) {
      slots_[in.dxa_addr / (config_.spad_size / 64)].failed = true;
    }
  }
  if (before.write_valid && in.write_ready) {
    const uint32_t bank = in.dxa_addr / (config_.spad_size / 128);
    auto& slot = slots_[bank / 2];
    slot.received[bank % 2] += __builtin_popcount(in.dxa_byteen);
    if (in.dxa_last) {
      slot.landed[bank % 2] = true;
    }
  }
  if (in.acquire_valid && before.acquire_ready) {
    slots_[in.acquire_slot].filling = false;
    slots_[in.acquire_slot].locked = true;
  }
  if (in.acquire_valid && ((before.slot_landed >> in.acquire_slot) & 1)
      && (!in.acquire_m || in.acquire_m > slots_[in.acquire_slot].rows)) {
    protocol_error_ = true;
  }
  if (in.release_valid) {
    auto& slot = slots_[in.release_slot];
    if ((before.slot_busy >> in.release_slot) & 1) {
      slot.locked = false;
      slot.landed = {};
    } else {
      protocol_error_ = true;
    }
  }
}
}
