// CMU C writer model: accumulator rows to global memory, one 64-byte line
// write per row chunk. Mirrors hw/rtl/cmu/VX_cmu_cwriter.sv register for
// register. Done means all writes were accepted, not that consumers see them;
// software visibility requires socket and cache synchronization.

#pragma once

#include <cstdint>
#include <deque>
#include <vector>

namespace vortex {

class CmuCWriter {
public:
  struct Config {
    uint32_t dim        = 16;
    uint32_t tile_m     = 128;
    uint32_t n_chunks   = 4;
    uint32_t acc_rows   = 512;
    uint32_t queue_size = 4;
    uint32_t mem_addr_w = 26;    // line address bits (32-bit byte address, 64-byte lines)
  };

  struct StoreOp {
    uint32_t acc_addr = 0, acc_stride = 0;
    uint32_t m = 0, n_chunks = 0;
    uint64_t dst_addr = 0;
    uint32_t dst_stride = 0;
    uint32_t tag = 0;
  };

  struct Inputs {
    bool                  store_valid = false;
    StoreOp               store;
    bool                  acc_rd_ready = false;
    std::vector<uint32_t> acc_rd_data;      // dim fp32: the row read last cycle
    bool                  mem_req_ready = false;
  };

  struct Outputs {
    bool                  store_ready = false;
    bool                  store_done_valid = false;
    uint32_t              store_done_tag = 0;
    bool                  acc_rd_valid = false;
    uint32_t              acc_rd_row = 0;
    bool                  mem_req_valid = false;
    uint64_t              mem_req_addr = 0;  // line address
    std::vector<uint32_t> mem_req_data;     // dim fp32
    bool                  busy = false;
    bool                  protocol_error = false;
  };

  CmuCWriter();
  explicit CmuCWriter(const Config& cfg);

  // Combinational outputs for these inputs, before the edge.
  Outputs outputs(const Inputs& in) const;
  void tick(const Inputs& in, bool reset = false);

private:
  struct Row {
    uint64_t line;
    std::vector<uint32_t> data;
  };

  Config   cfg_;
  uint32_t row_mask_, line_mask_, m_mask_, j_mask_, wl_mask_;
  uint32_t line_shift_;

  bool     active_ = false;
  uint32_t m_ = 0, n_ = 0, acc_stride_ = 0;
  uint64_t dst_stride_ = 0;
  uint32_t tag_ = 0;
  uint32_t rd_i_ = 0, rd_j_ = 0, rd_row_base_ = 0, rd_row_ = 0;
  uint64_t rd_line_base_ = 0, rd_line_ = 0;
  bool     rd_done_ = false;
  uint32_t wr_left_ = 0;
  uint32_t pending_ = 0;
  bool     rd_inflight_ = false;
  uint64_t rd_inflight_line_ = 0;
  bool     done_r_ = false;
  bool     protocol_error_ = false;
  std::deque<Row> queue_;
};

} // namespace vortex
