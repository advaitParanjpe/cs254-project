#include "cmu_cwriter.h"

namespace vortex {

namespace {

uint32_t clog2(uint32_t x) {
  uint32_t r = 0;
  while ((1u << r) < x) ++r;
  return r;
}

uint32_t log2up(uint32_t x) {
  uint32_t r = clog2(x);
  return r == 0 ? 1 : r;
}

uint32_t mask(uint32_t bits) {
  return bits >= 32 ? 0xffffffffu : ((1u << bits) - 1);
}

} // namespace

CmuCWriter::CmuCWriter() : CmuCWriter(Config()) {}

CmuCWriter::CmuCWriter(const Config& cfg) : cfg_(cfg) {
  row_mask_   = mask(log2up(cfg.acc_rows));
  line_mask_  = mask(cfg.mem_addr_w);
  m_mask_     = mask(clog2(cfg.tile_m + 1));
  j_mask_     = mask(clog2(cfg.n_chunks + 1));
  wl_mask_    = mask(clog2(cfg.tile_m + 1) + clog2(cfg.n_chunks + 1));
  line_shift_ = clog2(cfg.dim * 4);
}

CmuCWriter::Outputs CmuCWriter::outputs(const Inputs& in) const {
  Outputs o;
  o.store_ready = !active_;
  o.acc_rd_valid = active_ && !rd_done_ && pending_ < cfg_.queue_size;
  o.acc_rd_row = rd_row_;
  o.mem_req_valid = !queue_.empty();
  if (o.mem_req_valid) {
    o.mem_req_addr = queue_.front().line;
    o.mem_req_data = queue_.front().data;
  } else {
    o.mem_req_data.assign(cfg_.dim, 0);
  }
  bool wr_fire = o.mem_req_valid && in.mem_req_ready;
  bool last_write = wr_fire && wr_left_ == 1;
  o.store_done_valid = last_write || done_r_;
  o.store_done_tag = tag_;
  o.busy = active_;
  o.protocol_error = protocol_error_;
  return o;
}

void CmuCWriter::tick(const Inputs& in, bool reset) {
  const Outputs o = outputs(in);
  const bool rd_fire = o.acc_rd_valid && in.acc_rd_ready;
  const bool wr_fire = o.mem_req_valid && in.mem_req_ready;
  const bool last_write = wr_fire && wr_left_ == 1;
  const bool accept = in.store_valid && o.store_ready;

  // row queue (push the row read last cycle, pop the accepted write)
  if (reset) {
    queue_.clear();
  } else {
    if (wr_fire) queue_.pop_front();
    if (rd_inflight_) queue_.push_back({rd_inflight_line_, in.acc_rd_data});
  }

  if (reset) {
    active_ = false;
    pending_ = 0;
    rd_inflight_ = false;
    done_r_ = false;
    protocol_error_ = false;
    return;
  }

  done_r_ = false;
  rd_inflight_ = rd_fire;
  pending_ = pending_ + (rd_fire ? 1 : 0) - (wr_fire ? 1 : 0);

  if (accept) {
    const auto& s = in.store;
    const uint32_t line_bytes = cfg_.dim * 4;
    bool ok = s.m != 0 && s.m <= cfg_.tile_m && s.n_chunks != 0 && s.n_chunks <= cfg_.n_chunks &&
              (s.dst_addr % line_bytes) == 0 && (s.dst_stride % line_bytes) == 0;
    tag_ = s.tag;
    m_ = s.m & m_mask_;
    n_ = s.n_chunks & j_mask_;
    acc_stride_ = s.acc_stride & row_mask_;
    dst_stride_ = (s.dst_stride >> line_shift_) & line_mask_;
    rd_i_ = 0;
    rd_j_ = 0;
    rd_row_base_ = rd_row_ = s.acc_addr & row_mask_;
    rd_line_base_ = rd_line_ = (s.dst_addr >> line_shift_) & line_mask_;
    wr_left_ = (s.m * s.n_chunks) & wl_mask_;
    if (ok) {
      active_ = true;
      rd_done_ = false;
    } else {
      done_r_ = true;
      protocol_error_ = true;
    }
  }

  if (rd_fire) {
    rd_inflight_line_ = rd_line_;
    if (rd_j_ == ((n_ - 1) & j_mask_)) {
      rd_j_ = 0;
      uint32_t old_i = rd_i_;
      rd_i_ = (rd_i_ + 1) & m_mask_;
      rd_row_base_ = rd_row_ = (rd_row_base_ + acc_stride_) & row_mask_;
      rd_line_base_ = rd_line_ = (rd_line_base_ + dst_stride_) & line_mask_;
      if (old_i == ((m_ - 1) & m_mask_)) {
        rd_done_ = true;
      }
    } else {
      rd_j_ = (rd_j_ + 1) & j_mask_;
      rd_row_ = (rd_row_ + 1) & row_mask_;
      rd_line_ = (rd_line_ + 1) & line_mask_;
    }
  }

  if (wr_fire) {
    wr_left_ = (wr_left_ - 1) & wl_mask_;
    if (last_write) active_ = false;
  }
}

} // namespace vortex
