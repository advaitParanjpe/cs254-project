#pragma once

#include "types.h"
#include "cmu_core.h"

namespace vortex {

class CmuSocket : public SimObject<CmuSocket> {
public:
  std::vector<SimChannel<MemReq>> core_req_in, cache_req_out;
  std::vector<SimChannel<MemRsp>> core_rsp_out, cache_rsp_in;
  std::vector<SimChannel<MemReq>> dxa_req_in, lmem_req_out;
  SimChannel<MemReq> mem_req_out;
  SimChannel<MemRsp> mem_rsp_in;
  SimChannel<bool> busy_out;

  CmuSocket(const SimContext& ctx, const char* name);

protected:
  void on_reset();
  void on_tick();

private:
  CmuCoreModel model_;
  MemReq response_request_;
  uint32_t response_port_ = 0, response_offset_ = 0;
  bool read_active_ = false;
  uint32_t read_word_ = 0;
  std::shared_ptr<mem_block_t> read_data_;
  uint32_t flush_state_ = 0, flush_core_ = 0;
  std::vector<uint32_t> pending_;
  bool reported_busy_ = false;
  friend class SimObject<CmuSocket>;
};

}
