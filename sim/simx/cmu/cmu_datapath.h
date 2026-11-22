// CMU datapath model: operand SRAM, systolic array, accumulator SRAM and the
// block executor. Mirrors hw/rtl/cmu/VX_cmu_datapath.sv (and VX_cmu_spad.sv,
// VX_cmu_acc.sv) register for register; see those files for the interface.

#pragma once

#include "cmu_array.h"
#include <array>
#include <cstdint>
#include <deque>
#include <vector>

namespace vortex {

class CmuDatapath {
public:
  struct Config {
    uint32_t dim        = 16;
    uint32_t tile_m     = 128;
    uint32_t spad_size  = 65536;
    uint32_t spad_banks = 4;
    uint32_t acc_size   = 32768;
    uint32_t read_delay = 4;
    uint32_t out_delay  = 1;
  };

  struct BlockOp {
    uint32_t a_addr = 0, a_stride = 0;
    uint32_t b_addr = 0, b_stride = 0;
    uint32_t acc_addr = 0, acc_stride = 0;
    uint32_t m = 0;
    bool     accumulate = false;
    uint32_t tag = 0;
  };

  struct Inputs {
    bool                  wr_valid = false;
    uint32_t              wr_addr = 0;
    std::vector<uint8_t>  wr_data;      // dim * 2 bytes
    uint64_t              wr_byteen = 0;
    bool                  block_valid = false;
    BlockOp               block;
    bool                  acc_rd_valid = false;
    uint32_t              acc_rd_row = 0;
  };

  struct Outputs {
    bool                  wr_ready = false;
    bool                  block_ready = false;
    bool                  block_done_valid = false;
    uint32_t              block_done_tag = 0;
    bool                  acc_rd_ready = false;
    std::vector<uint32_t> acc_rd_data;  // dim fp32 (RAM output register)
    bool                  protocol_error = false;
  };

  CmuDatapath();
  explicit CmuDatapath(const Config& cfg);

  // Combinational outputs for these inputs, before the edge.
  Outputs outputs(const Inputs& in) const;
  void tick(const Inputs& in, bool reset = false);

  // Backdoor access for tests.
  uint32_t acc_word(uint32_t row, uint32_t col) const { return acc_mem_[row][col]; }
  uint32_t latency_lead() const { return cfg_.dim + cfg_.read_delay + 1; }

private:
  struct Entry {
    bool active = false;
    uint32_t s = 0, m = 0;
    uint32_t a_ptr = 0, b_ptr = 0, a_stride = 0, b_stride = 0;
    uint32_t acc_ptr = 0, acc_stride = 0;
    bool accumulate = false;
    uint32_t tag = 0;
  };
  struct ReqTag {
    bool a_valid = false, b_valid = false;
    bool first = false, last = false, accumulate = false;
    uint32_t row = 0, tag = 0;
  };
  struct AccStage {
    bool valid = false;
    uint32_t row = 0;
    std::vector<uint32_t> data;
    bool accumulate = false, last = false;
    uint32_t tag = 0;
  };
  struct Comb;   // values derived from the pre-edge state

  Comb comb(const Inputs& in) const;
  uint32_t spad_bank(uint32_t addr) const { return addr / bank_rows_; }

  Config   cfg_;
  uint32_t spad_rows_, bank_rows_, acc_rows_;
  uint32_t spad_mask_, acc_mask_;

  // executor
  uint32_t wait_ = 0;
  uint32_t alloc_ = 0;
  std::array<Entry, 2> e_;
  bool exec_error_ = false;

  // operand SRAM
  std::vector<std::vector<uint8_t>> spad_mem_;   // [row][byte]
  std::vector<std::vector<uint8_t>> bank_out_;   // [bank] RAM output register
  uint32_t ra_bank_r_ = 0, rb_bank_r_ = 0;
  std::deque<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> spad_pipe_;   // read_delay-1
  bool spad_error_ = false;

  // request tags delayed with the SRAM read
  std::deque<ReqTag> req_pipe_;   // read_delay

  CmuArray array_;

  // accumulator
  std::vector<std::vector<uint32_t>> acc_mem_;
  std::vector<uint32_t> acc_out_;
  AccStage s1_, s2_;
  bool acc_error_ = false;
};

} // namespace vortex
