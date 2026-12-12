#include "cmu_datapath.h"
#include <rvfloats.h>
#include <cstring>

namespace vortex {

namespace {

uint32_t log2up(uint32_t x) {
  uint32_t r = 0;
  while ((1u << r) < x) ++r;
  return r == 0 ? 1 : r;
}

uint32_t clog2(uint32_t x) {
  uint32_t r = 0;
  while ((1u << r) < x) ++r;
  return r;
}

// Array metadata: tag | row << 32 | accumulate << 41 | last << 42 (row is 9 bits
// by default; the shift only needs to clear the tag).
constexpr uint32_t kRowShift = 32;

} // namespace

struct CmuDatapath::Comb {
  bool b_phase[2], a_phase[2];
  bool ra_valid, rb_valid;
  uint32_t ra_sel, rb_sel;
  uint32_t ra_addr, rb_addr;
  bool a_first, a_last;
  bool block_ready, accept;
  uint32_t wr_bank, ra_bank, rb_bank;
  bool rb_lost, wr_ready;
  std::vector<uint8_t> ra_data, rb_data;   // SRAM outputs (pre-edge)
  ReqTag req;                              // delayed request tag (pre-edge)
  CmuArray::Outputs arr;                   // array outputs (pre-edge)
  bool acc_wr_valid, acc_accumulate, acc_last;
  uint32_t acc_row, acc_tag;
  bool rmw_read, rd_ready, c_read;
};

CmuDatapath::CmuDatapath() : CmuDatapath(Config()) {}

CmuDatapath::CmuDatapath(const Config& cfg)
  : cfg_(cfg)
  , array_(cfg.dim, cfg.out_delay) {
  spad_rows_ = cfg.spad_size / (cfg.dim * 2);
  bank_rows_ = spad_rows_ / cfg.spad_banks;
  acc_rows_  = cfg.acc_size / (cfg.dim * 4);
  spad_mask_ = (1u << log2up(spad_rows_)) - 1;
  acc_mask_  = (1u << log2up(acc_rows_)) - 1;
  spad_mem_.assign(spad_rows_, std::vector<uint8_t>(cfg.dim * 2, 0));
  bank_out_.assign(cfg.spad_banks, std::vector<uint8_t>(cfg.dim * 2, 0));
  for (uint32_t i = 0; i + 1 < cfg.read_delay; ++i) {
    spad_pipe_.emplace_back(std::vector<uint8_t>(cfg.dim * 2, 0), std::vector<uint8_t>(cfg.dim * 2, 0));
  }
  req_pipe_.assign(cfg.read_delay, ReqTag{});
  acc_mem_.assign(acc_rows_, std::vector<uint32_t>(cfg.dim, 0));
  acc_out_.assign(cfg.dim, 0);
  s1_.data.assign(cfg.dim, 0);
  s2_.data.assign(cfg.dim, 0);
}

CmuDatapath::Comb CmuDatapath::comb(const Inputs& in) const {
  const uint32_t dim = cfg_.dim;
  Comb c;
  for (int e = 0; e < 2; ++e) {
    c.b_phase[e] = e_[e].active && e_[e].s >= 1 && e_[e].s <= dim;
    c.a_phase[e] = e_[e].active && e_[e].s > dim;
  }
  c.rb_valid = c.b_phase[0] || c.b_phase[1];
  c.rb_sel   = c.b_phase[1] ? 1 : 0;
  c.ra_valid = c.a_phase[0] || c.a_phase[1];
  c.ra_sel   = c.a_phase[1] ? 1 : 0;
  c.rb_addr  = e_[c.rb_sel].b_ptr;
  c.ra_addr  = e_[c.ra_sel].a_ptr;
  const uint32_t s_mask = (1u << clog2(dim + cfg_.tile_m + 1)) - 1;
  uint32_t a_index = (e_[c.ra_sel].s - (dim + 1)) & s_mask;
  c.a_first = (a_index == 0);
  c.a_last  = (a_index == ((e_[c.ra_sel].m - 1) & s_mask));

  c.block_ready = (wait_ == 0) && !e_[alloc_].active;
  c.accept = in.block_valid && c.block_ready;

  c.wr_bank = spad_bank(in.wr_addr & spad_mask_);
  c.ra_bank = spad_bank(c.ra_addr);
  c.rb_bank = spad_bank(c.rb_addr);
  c.rb_lost = c.ra_valid && c.rb_valid && c.ra_bank == c.rb_bank;
  c.wr_ready = !(c.ra_valid && c.ra_bank == c.wr_bank) && !(c.rb_valid && c.rb_bank == c.wr_bank);

  if (spad_pipe_.empty()) {
    c.ra_data = bank_out_[ra_bank_r_];
    c.rb_data = bank_out_[rb_bank_r_];
  } else {
    c.ra_data = spad_pipe_.front().first;
    c.rb_data = spad_pipe_.front().second;
  }
  c.req = req_pipe_.front();

  c.arr = array_.outputs();
  c.acc_wr_valid   = c.arr.valid;
  c.acc_tag        = static_cast<uint32_t>(c.arr.meta);
  c.acc_row        = static_cast<uint32_t>(c.arr.meta >> kRowShift) & acc_mask_;
  c.acc_accumulate = (c.arr.meta >> (kRowShift + 9)) & 1;
  c.acc_last       = (c.arr.meta >> (kRowShift + 10)) & 1;
  c.rmw_read = c.acc_wr_valid && c.acc_accumulate;
  c.rd_ready = !c.rmw_read;
  c.c_read   = in.acc_rd_valid && c.rd_ready;
  return c;
}

CmuDatapath::Outputs CmuDatapath::outputs(const Inputs& in) const {
  Comb c = comb(in);
  Outputs o;
  o.wr_ready = c.wr_ready;
  o.block_ready = c.block_ready;
  o.block_done_valid = s2_.valid && s2_.last;
  o.block_done_tag = s2_.tag;
  o.acc_rd_ready = c.rd_ready;
  o.acc_rd_data = acc_out_;
  o.protocol_error = exec_error_ || spad_error_ || acc_error_;
  return o;
}

void CmuDatapath::tick(const Inputs& in, bool reset) {
  const uint32_t dim = cfg_.dim;
  const Comb c = comb(in);

  // ---- array (its inputs are the delayed SRAM data and request tags) ----
  CmuArray::Inputs ai;
  ai.a_valid = c.req.a_valid;
  ai.a.resize(dim);
  ai.w.resize(dim);
  for (uint32_t i = 0; i < dim; ++i) {
    uint16_t av, bv;
    std::memcpy(&av, &c.ra_data[2 * i], 2);
    std::memcpy(&bv, &c.rb_data[2 * i], 2);
    ai.a[i] = av;
    ai.w[i] = c.req.b_valid ? bv : 0;
  }
  ai.flip = c.req.a_valid && c.req.first;
  ai.meta = uint64_t(c.req.tag)
          | (uint64_t(c.req.row & acc_mask_) << kRowShift)
          | (uint64_t(c.req.accumulate) << (kRowShift + 9))
          | (uint64_t(c.req.last) << (kRowShift + 10));
  array_.tick(ai, reset);

  // ---- accumulator ----
  std::vector<uint32_t> sum(dim);
  for (uint32_t i = 0; i < dim; ++i) {
    sum[i] = rv_fadd_s(acc_out_[i], s1_.data[i], 0, nullptr);
  }
  if (c.rmw_read || c.c_read) {   // read first, then the write below
    acc_out_ = acc_mem_[(c.rmw_read ? c.acc_row : in.acc_rd_row) & acc_mask_];
  }
  if (s2_.valid) {
    acc_mem_[s2_.row] = s2_.data;
  }
  if (!reset && c.rmw_read &&
      ((s1_.valid && s1_.row == c.acc_row) || (s2_.valid && s2_.row == c.acc_row))) {
    acc_error_ = true;
  }
  AccStage n2;
  n2.valid = s1_.valid;
  n2.row = s1_.row;
  n2.data = s1_.accumulate ? sum : s1_.data;
  n2.last = s1_.last;
  n2.tag = s1_.tag;
  s2_ = n2;
  s1_.valid = c.acc_wr_valid;
  s1_.row = c.acc_row;
  s1_.data = c.arr.data;
  s1_.accumulate = c.acc_accumulate;
  s1_.last = c.acc_last;
  s1_.tag = c.acc_tag;
  if (reset) {
    s1_.valid = s2_.valid = false;
    acc_error_ = false;
  }

  // ---- operand SRAM ----
  if (!spad_pipe_.empty()) {
    spad_pipe_.pop_front();
    spad_pipe_.emplace_back(bank_out_[ra_bank_r_], bank_out_[rb_bank_r_]);
  }
  for (uint32_t b = 0; b < cfg_.spad_banks; ++b) {
    bool a_here = c.ra_valid && c.ra_bank == b;
    bool b_here = c.rb_valid && c.rb_bank == b && !c.rb_lost;
    if (a_here || b_here) {
      bank_out_[b] = spad_mem_[a_here ? c.ra_addr : c.rb_addr];
    }
  }
  if (in.wr_valid && c.wr_ready) {
    auto& row = spad_mem_[in.wr_addr & spad_mask_];
    for (uint32_t i = 0; i < dim * 2; ++i) {
      if ((in.wr_byteen >> i) & 1) {
        row[i] = in.wr_data[i];
      }
    }
  }
  ra_bank_r_ = c.ra_bank;
  rb_bank_r_ = c.rb_bank;
  if (reset) {
    spad_error_ = false;
  } else if (c.rb_lost) {
    spad_error_ = true;
  }

  // ---- request tags ----
  ReqTag t;
  t.a_valid = c.ra_valid;
  t.b_valid = c.rb_valid;
  t.first = c.a_first;
  t.last = c.a_last;
  t.accumulate = e_[c.ra_sel].accumulate;
  t.row = e_[c.ra_sel].acc_ptr;
  t.tag = e_[c.ra_sel].tag;
  req_pipe_.pop_front();
  req_pipe_.push_back(t);
  if (reset) {
    for (auto& r : req_pipe_) {
      r.a_valid = r.b_valid = false;
    }
  }

  // ---- executor ----
  if (reset) {
    wait_ = 0;
    alloc_ = 0;
    e_[0].active = e_[1].active = false;
    exec_error_ = false;
    return;
  }
  const uint32_t m_bits = clog2(cfg_.tile_m + 1);
  const uint32_t m_mask = (1u << m_bits) - 1;
  const uint32_t sp_mask = (1u << clog2(cfg_.tile_m + 1)) - 1;
  if (wait_ != 0) {
    --wait_;
  }
  for (int e = 0; e < 2; ++e) {
    auto& x = e_[e];
    if (!x.active) {
      continue;
    }
    bool last_a = c.a_phase[e] && x.s == dim + x.m;
    if (c.b_phase[e] && x.s != dim) {
      x.b_ptr = (x.b_ptr - x.b_stride) & spad_mask_;
    }
    if (c.a_phase[e]) {
      x.a_ptr = (x.a_ptr + x.a_stride) & spad_mask_;
      x.acc_ptr = (x.acc_ptr + x.acc_stride) & acc_mask_;
    }
    x.s = x.s + 1;
    if (last_a) {
      x.active = false;
    }
  }
  if (c.accept) {
    const auto& b = in.block;
    uint32_t m = b.m & m_mask;
    uint32_t spacing = (m > dim) ? m : dim;
    wait_ = (spacing - 1) & sp_mask;
    auto& x = e_[alloc_];
    x.active = true;
    x.s = 1;
    x.m = m;
    x.b_ptr = (b.b_addr + (dim - 1) * b.b_stride) & spad_mask_;
    x.b_stride = b.b_stride & spad_mask_;
    x.a_ptr = b.a_addr & spad_mask_;
    x.a_stride = b.a_stride & spad_mask_;
    x.acc_ptr = b.acc_addr & acc_mask_;
    x.acc_stride = b.acc_stride & acc_mask_;
    x.accumulate = b.accumulate;
    x.tag = b.tag;
    if (b.m == 0 || b.m > cfg_.tile_m) {
      exec_error_ = true;
    }
    alloc_ ^= 1;
  }
  if ((c.b_phase[0] && c.b_phase[1]) || (c.a_phase[0] && c.a_phase[1])) {
    exec_error_ = true;
  }
}

} // namespace vortex
