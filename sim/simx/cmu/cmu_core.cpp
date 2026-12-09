#include "cmu_core.h"
#include <cstring>

namespace vortex {

struct CmuCoreModel::Comb {
  Outputs out;
  CmuCommandModel::Inputs front;
  CmuOperandIngressModel::Inputs ingress;
  CmuSequencerModel::Inputs seq;
  CmuDatapath::Inputs dp;
  CmuCWriter::Inputs cw;
  bool load = false, fence = false, bad = false, fire = false;
};

CmuCoreModel::CmuCoreModel(uint32_t clients)
  : frontend_(clients), ingress_(CmuOperandIngressModel::Config{})
  , datapath_(CmuDatapath::Config{VX_CFG_CMU_DIM, VX_CFG_CMU_TILE_M,
      VX_CFG_CMU_SPAD_SIZE, VX_CFG_CMU_SPAD_BANKS, VX_CFG_CMU_ACC_SIZE,
      VX_CFG_CMU_SPAD_READ_DELAY, VX_CFG_CMU_MESH_OUTPUT_DELAY})
  , writer_(CmuCWriter::Config{VX_CFG_CMU_DIM, VX_CFG_CMU_TILE_M,
      VX_CFG_CMU_TILE_N / VX_CFG_CMU_DIM, VX_CFG_CMU_ACC_SIZE / 64,
      4, VX_CFG_MEM_ADDR_WIDTH - 6}) {}

CmuCoreModel::Comb CmuCoreModel::comb(const Inputs& in) const {
  Comb c;
  auto front = frontend_.outputs(in.mmio);
  auto seq = sequencer_.outputs();
  const auto& w = front.command.words;
  const auto opcode = front.command.opcode;
  c.load = opcode == VX_CMU_OP_LOAD;
  c.fence = opcode == VX_CMU_OP_FENCE;
  const bool engine = opcode == VX_CMU_OP_COMPUTE || opcode == VX_CMU_OP_STORE;
  const uint64_t dst = uint64_t(w[VX_CMU_DESC_DST_HI]) << 32 | w[VX_CMU_DESC_DST_LO];
  const uint64_t end = dst + uint64_t(w[VX_CMU_DESC_M]) * w[VX_CMU_DESC_STRIDE];
  c.bad = (c.load && (w[VX_CMU_DESC_SLOT] > 1 || !w[VX_CMU_DESC_M] || w[VX_CMU_DESC_M] > VX_CFG_CMU_TILE_M))
      || (opcode == VX_CMU_OP_STORE && (dst < VX_MEM_USER_BASE_ADDR || end <= dst || (end >> VX_CFG_MEM_ADDR_WIDTH)));
  for (uint32_t i = 9; i < VX_CMU_DESC_WORDS; ++i) {
    c.bad |= w[i] != 0;
  }
  auto& ig = c.ingress;
  ig.reset = in.mmio.reset;
  ig.fill_valid = front.command_valid && c.load && !c.bad;
  ig.fill_slot = w[VX_CMU_DESC_SLOT] & 1;
  ig.fill_m = w[VX_CMU_DESC_M];
  ig.dxa_valid = in.dxa_valid;
  ig.dxa_addr = in.dxa_addr;
  ig.dxa_data = in.dxa_data;
  ig.dxa_byteen = in.dxa_byteen;
  ig.dxa_last = in.dxa_last;
  ig.acquire_valid = seq.slot_acquire_valid;
  ig.acquire_slot = seq.slot_acquire_id;
  ig.acquire_m = seq.slot_acquire_m;
  ig.release_valid = seq.slot_release_valid;
  ig.release_slot = seq.slot_release_id;
  auto ingress = ingress_.outputs(ig);

  c.cw.mem_req_ready = mem_state_ == 0 && in.mem_ready;
  auto cw = writer_.outputs(c.cw);
  c.dp.wr_valid = ingress.write_valid;
  c.dp.wr_addr = ingress.write_addr;
  c.dp.wr_data.resize(32);
  std::memcpy(c.dp.wr_data.data(), ingress.write_data.data(), 32);
  c.dp.wr_byteen = ingress.write_byteen;
  c.dp.block_valid = seq.block_valid;
  const auto& b = seq.block;
  c.dp.block = {b.a_addr, b.a_stride, b.b_addr, b.b_stride, b.acc_addr, b.acc_stride, b.m, b.accumulate, b.tag};
  c.dp.acc_rd_valid = cw.acc_rd_valid;
  c.dp.acc_rd_row = cw.acc_rd_row;
  auto dp = datapath_.outputs(c.dp);
  ig.write_ready = dp.wr_ready;
  ingress = ingress_.outputs(ig);

  c.cw.store_valid = seq.store_valid;
  const auto& st = seq.store;
  c.cw.store = {st.acc_addr, st.acc_stride, st.m, st.n_chunks, st.dst_addr, st.dst_stride, st.tag};
  c.cw.acc_rd_ready = dp.acc_rd_ready;
  c.cw.acc_rd_data = dp.acc_rd_data;
  cw = writer_.outputs(c.cw);

  c.seq.reset = in.mmio.reset;
  c.seq.command_valid = front.command_valid && engine && !c.bad;
  c.seq.command = {opcode, front.command.core, w[VX_CMU_DESC_TAG], w[VX_CMU_DESC_SLOT],
      w[VX_CMU_DESC_M], w[VX_CMU_DESC_ACC], bool(w[VX_CMU_DESC_ACCUMULATE] & 1),
      w[VX_CMU_DESC_NCHUNKS], dst, w[VX_CMU_DESC_STRIDE]};
  c.seq.slot_acquire_ready = ingress.acquire_ready;
  c.seq.block_ready = dp.block_ready;
  c.seq.block_done_valid = dp.block_done_valid;
  c.seq.block_done_tag = dp.block_done_tag;
  c.seq.store_ready = cw.store_ready;
  c.seq.store_done_valid = cw.store_done_valid;
  c.seq.store_done_tag = cw.store_done_tag;
  c.seq.completion_ready = front.completion_ready;

  c.front = in.mmio;
  c.front.command_ready = c.bad || (c.load ? ingress.fill_ready : (c.fence || seq.command_ready));
  c.front.completion_valid = local_done_ || seq.completion_valid;
  c.front.completion_error = local_done_ ? local_error_ : seq.completion_error;
  c.front.slot_status = ingress.slot_landed | (ingress.slot_busy << 2);
  c.front.protocol_error = ingress.protocol_error || seq.protocol_error || dp.protocol_error || cw.protocol_error;
  c.fire = front.command_valid && c.front.command_ready;
  c.out.mmio = frontend_.outputs(c.front);
  c.out.dxa_ready = ingress.dxa_ready;
  c.out.mem_valid = mem_state_ == 1 || (mem_state_ == 0 && cw.mem_req_valid);
  c.out.mem_write = mem_state_ == 0;
  c.out.mem_addr = (mem_state_ == 0 ? cw.mem_req_addr : read_line_) * 64;
  c.out.mem_data = cw.mem_req_data;
  c.out.sync_valid = fence_pending_ && !fence_sent_ && mem_state_ == 0;
  c.out.sync_core = front.command.core;
  c.out.busy = front.busy || mem_state_ != 0;
  return c;
}

CmuCoreModel::Outputs CmuCoreModel::outputs(const Inputs& in) const {
  return comb(in).out;
}

void CmuCoreModel::tick(const Inputs& in) {
  auto c = comb(in);
  if (in.mmio.reset) {
    local_done_ = fence_pending_ = fence_sent_ = false;
    local_error_ = mem_state_ = 0;
    read_line_ = 0;
  } else {
    if (local_done_ && c.out.mmio.completion_ready) {
      local_done_ = false;
    }
    if (c.fire && (c.load || c.bad)) {
      local_done_ = true;
      local_error_ = c.bad ? VX_CMU_ERR_ARGUMENT : VX_CMU_OK;
    }
    if (c.fire && c.fence && !c.bad) {
      fence_pending_ = true;
    }
    if (fence_sent_ && in.sync_done) {
      fence_pending_ = fence_sent_ = false;
      local_done_ = true;
      local_error_ = 0;
    }
    if (c.out.sync_valid && in.sync_ready) {
      fence_sent_ = true;
    }
    if (mem_state_ == 2 && in.mem_response) {
      mem_state_ = 0;
    } else if (c.out.mem_valid && in.mem_ready) {
      if (mem_state_ == 0) {
        read_line_ = c.out.mem_addr / 64;
        mem_state_ = 1;
      } else {
        mem_state_ = 2;
      }
    }
  }
  frontend_.tick(c.front);
  ingress_.tick(c.ingress);
  sequencer_.tick(c.seq);
  datapath_.tick(c.dp, in.mmio.reset);
  writer_.tick(c.cw, in.mmio.reset);
}

}
