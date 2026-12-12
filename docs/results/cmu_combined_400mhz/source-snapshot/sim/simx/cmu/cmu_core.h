#pragma once

#include "cmu_command.h"
#include "cmu_operand_ingress.h"
#include "cmu_sequencer.h"
#include "cmu_datapath.h"
#include "cmu_cwriter.h"
#include "cmu_write_window.h"
#include "cmu_epilogue.h"

namespace vortex {

class CmuCoreModel {
public:
  struct Inputs {
    CmuCommandModel::Inputs mmio;
    bool dxa_valid = false;
    uint32_t dxa_addr = 0, dxa_byteen = 0;
    std::array<uint32_t, 8> dxa_data{};
    bool dxa_last = false;
    bool mem_ready = false, mem_response = false;
    bool sync_ready = false, sync_done = false;
  };
  struct Outputs {
    CmuCommandModel::Outputs mmio;
    bool dxa_ready = false;
    bool mem_valid = false, mem_write = false, mem_response_ready = false;
    uint64_t mem_addr = 0;
    std::vector<uint32_t> mem_data;
    bool sync_valid = false;
    uint32_t sync_core = 0;
    bool busy = false;
  };

  explicit CmuCoreModel(uint32_t clients);
  Outputs outputs(const Inputs& in) const;
  void tick(const Inputs& in);

private:
  struct Comb;
  Comb comb(const Inputs& in) const;
  CmuCommandModel frontend_;
  CmuOperandIngressModel ingress_;
  CmuSequencerModel sequencer_;
  CmuDatapath datapath_;
  CmuCWriter writer_;
  CmuEpilogue epilogue_;
  bool local_done_ = false, fence_pending_ = false, fence_sent_ = false;
  uint32_t local_error_ = 0;
  CmuWriteWindow write_window_{VX_CFG_CMU_WRITE_WINDOW};
};

}
