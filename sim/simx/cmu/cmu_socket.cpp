#include "cmu_socket.h"
#include "constants.h"
#include "mem_block_pool.h"
#include <cstring>

namespace vortex {

CmuSocket::CmuSocket(const SimContext& ctx, const char* name)
  : SimObject<CmuSocket>(ctx, name)
  , core_req_in(VX_CFG_SOCKET_SIZE * VX_CFG_DCACHE_NUM_REQS, this)
  , cache_req_out(core_req_in.size(), this)
  , core_rsp_out(core_req_in.size(), this)
  , cache_rsp_in(core_req_in.size(), this)
  , dxa_req_in(VX_CFG_SOCKET_SIZE, this)
  , lmem_req_out(VX_CFG_SOCKET_SIZE, this)
  , mem_req_out(this), mem_rsp_in(this), busy_out(this)
  , model_(VX_CFG_SOCKET_SIZE), pending_(core_req_in.size(), 0) {
  static_assert(VX_CFG_LMEM_NUM_BANKS * (VX_CFG_XLEN / 8) == 32, "CMU requires 32-byte DXA rows");
}

void CmuSocket::on_reset() {
  CmuCoreModel::Inputs in;
  in.mmio.reset = true;
  model_.tick(in);
  response_request_ = {};
  read_active_ = false;
  read_word_ = 0;
  read_data_ = make_mem_block();
  response_port_ = response_offset_ = flush_state_ = flush_core_ = 0;
  std::fill(pending_.begin(), pending_.end(), 0);
  reported_busy_ = false;
}

void CmuSocket::on_tick() {
  CmuCoreModel::Inputs in;
  const uint32_t ports = core_req_in.size();
  uint32_t selected = ports;
  uint32_t selected_offset = 0;
  for (uint32_t p = 0; p < ports; ++p) {
    if (core_req_in[p].empty()) {
      continue;
    }
    const auto& r = core_req_in[p].peek();
    bool mmio = r.addr >= VX_CMU_MMIO_BASE && r.addr < VX_CMU_MMIO_BASE + VX_CMU_MMIO_SIZE
        && r.op != MemOp::FLUSH;
    if (mmio && !read_active_ && selected == ports) {
      selected = p;
      uint32_t count = 0;
      for (uint32_t w = 0; w < VX_CFG_MEM_BLOCK_SIZE / 4; ++w) {
        if ((r.byteen >> (w * 4)) & 0xf) {
          selected_offset = w * 4;
          ++count;
        }
      }
      if (!r.is_write()) {
        selected_offset = r.addr & (VX_CFG_MEM_BLOCK_SIZE - 1) & ~(DCACHE_WORD_SIZE - 1);
      }
      auto& q = in.mmio.request;
      q.core = p / VX_CFG_DCACHE_NUM_REQS;
      q.address = ((r.addr & ~uint64_t(VX_CFG_MEM_BLOCK_SIZE - 1)) + selected_offset) & 0xfff;
      q.write = r.is_write();
      if (r.data) {
        std::memcpy(&q.data, r.data->data() + selected_offset, 4);
      }
      q.byte_enable = count == 1 ? ((r.byteen >> selected_offset) & 0xf) : 0;
      in.mmio.request_valid = true;
    }
  }
  const bool read_last = read_word_ == DCACHE_WORD_SIZE / 4 - 1;
  if (read_active_) {
    in.mmio.request_valid = !model_.outputs(in).mmio.response_valid;
    in.mmio.request.core = response_port_ / VX_CFG_DCACHE_NUM_REQS;
    in.mmio.request.address = ((response_request_.addr & ~uint64_t(DCACHE_WORD_SIZE - 1)) + read_word_ * 4) & 0xfff;
    in.mmio.request.write = false;
  }
  in.mmio.response_ready = response_request_.is_write() || !read_last || !core_rsp_out[response_port_].full();
  uint32_t dxa_port = dxa_req_in.size();
  for (uint32_t p = 0; p < dxa_req_in.size(); ++p) {
    if (dxa_req_in[p].empty()) {
      continue;
    }
    const auto& r = dxa_req_in[p].peek();
    if ((r.addr & VX_CMU_DXA_BASE) && dxa_port == dxa_req_in.size()) {
      dxa_port = p;
      const uint32_t offset = (r.byteen & 0xffffffffu) ? 0 : 32;
      in.dxa_valid = true;
      in.dxa_addr = ((r.addr + offset) & 0xffff) / 32;
      in.dxa_byteen = r.byteen >> offset;
      std::memcpy(in.dxa_data.data(), r.data->data() + offset, 32);
      in.dxa_last = r.flags.dxa_notify_done;
    } else if (!(r.addr & VX_CMU_DXA_BASE) && lmem_req_out[p].try_send(r, 0)) {
      dxa_req_in[p].pop();
    }
  }
  in.mem_ready = !mem_req_out.full();
  in.mem_response = !mem_rsp_in.empty();
  in.sync_ready = flush_state_ == 0;
  in.sync_done = flush_state_ == 4;
  auto out = model_.outputs(in);

  const bool final_read_response = out.mmio.response_valid && read_active_ && read_last;
  const bool start_read_active = read_active_;
  if (out.mmio.response_valid && in.mmio.response_ready && read_active_) {
    std::memcpy(read_data_->data() + response_offset_ + read_word_ * 4, &out.mmio.response.data, 4);
    if (read_last) {
      core_rsp_out[response_port_].send(MemRsp{response_request_.tag,
          response_request_.hart_id, response_request_.uuid, read_data_}, 0);
      read_active_ = false;
    } else {
      ++read_word_;
    }
  }
  bool reads_pending = false;
  for (uint32_t p = 0; p < ports; ++p) {
    if (p / VX_CFG_DCACHE_NUM_REQS == flush_core_) {
      reads_pending |= pending_[p] != 0;
    }
  }
  const auto old_flush_state = flush_state_;
  for (uint32_t p = 0; p < ports; ++p) {
    const bool flushing = old_flush_state != 0 && p / VX_CFG_DCACHE_NUM_REQS == flush_core_;
    const bool flush_port = flushing && p % VX_CFG_DCACHE_NUM_REQS == 0;
    if (!cache_rsp_in[p].empty()) {
      const auto& rsp = cache_rsp_in[p].peek();
      if (flush_port && old_flush_state == 3) {
        cache_rsp_in[p].pop();
        flush_state_ = 4;
      } else if (!(final_read_response && response_port_ == p)
          && core_rsp_out[p].try_send(rsp, 0)) {
        cache_rsp_in[p].pop();
        assert(pending_[p] != 0);
        --pending_[p];
      }
    }
    if (flush_port && old_flush_state == 2) {
      MemReq req(MemOp::FLUSH, VX_MEM_USER_BASE_ADDR);
      req.byteen = ~uint64_t(0);
      if (cache_req_out[p].try_send(req, 0)) {
        flush_state_ = 3;
      }
    } else if (!flushing && !core_req_in[p].empty()) {
      const auto& req = core_req_in[p].peek();
      const bool mmio = req.addr >= VX_CMU_MMIO_BASE && req.addr < VX_CMU_MMIO_BASE + VX_CMU_MMIO_SIZE
          && req.op != MemOp::FLUSH;
      if (!mmio && cache_req_out[p].try_send(req, 0)) {
        if (!req.is_write()) {
          ++pending_[p];
        }
        core_req_in[p].pop();
      }
    }
  }
  if (old_flush_state == 1 && !reads_pending) {
    flush_state_ = 2;
  }
  if (old_flush_state == 4) {
    flush_state_ = 0;
  }
  if (out.sync_valid && in.sync_ready) {
    flush_core_ = out.sync_core;
    flush_state_ = 1;
  }
  if (!start_read_active && out.mmio.request_ready && in.mmio.request_valid) {
    response_request_ = core_req_in[selected].peek();
    response_port_ = selected;
    response_offset_ = selected_offset;
    if (!response_request_.is_write()) {
      read_active_ = true;
      read_word_ = 0;
      read_data_ = make_mem_block();
    }
    core_req_in[selected].pop();
  }
  if (in.dxa_valid && out.dxa_ready) {
    dxa_req_in[dxa_port].pop();
  }
  if (out.mem_valid && in.mem_ready) {
    auto payload = make_mem_block();
    if (out.mem_write) {
      std::memcpy(payload->data(), out.mem_data.data(), 64);
    }
    mem_req_out.send(MemReq{out.mem_write ? MemOp::ST : MemOp::LD,
        out.mem_addr, payload, ~uint64_t(0), 0, 0, 0}, 0);
  }
  if (in.mem_response && out.mem_response_ready) {
    mem_rsp_in.pop();
  }
  if (out.busy != reported_busy_ && busy_out.try_send(out.busy, 0)) {
    reported_busy_ = out.busy;
  }
  model_.tick(in);
}

}
