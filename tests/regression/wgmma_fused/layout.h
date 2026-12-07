#pragma once
#include <tensor_cfg.h>

namespace fused_wg {
using cfg = vortex::tensor::wgmma_config_t<VX_CFG_NUM_THREADS,
    vortex::tensor::fp16, vortex::tensor::fp32, 32>;
constexpr uint32_t rows = 4 * cfg::xtileM;
constexpr uint32_t columns = 2 * cfg::xtileN;
constexpr uint32_t stage_k = 64;
constexpr uint32_t a_elements = rows * stage_k;
constexpr uint32_t b_elements = stage_k * columns;
constexpr uint32_t buffer_elements = a_elements + b_elements;
constexpr uint32_t local_bytes = 2 * buffer_elements * sizeof(uint16_t);
static_assert(VX_CFG_NUM_THREADS == 8 && VX_CFG_ISSUE_WIDTH == 1
    && VX_CFG_NUM_WARPS == 8, "Fused WGMMA requires NT=8, IW=1, NW=8");
static_assert(cfg::b_blk_k == cfg::tileK, "Packed stages require TCU_FEDP2K");
static_assert(local_bytes <= (1u << VX_CFG_LMEM_LOG_SIZE), "Insufficient local memory");
static_assert(columns == 64 && stage_k % cfg::tileK == 0, "Unsupported tile geometry");

constexpr uint32_t a_index(uint32_t r, uint32_t k) {
  return (k / cfg::tileK * 4 + r / cfg::xtileM) * cfg::xtileM * cfg::tileK
      + r % cfg::xtileM * cfg::tileK + k % cfg::tileK;
}
constexpr uint32_t b_index(uint32_t k, uint32_t c) {
  return (k / cfg::tileK * 2 + c / cfg::xtileN) * cfg::tileK * cfg::xtileN
      + (c % cfg::xtileN / cfg::tcN) * cfg::b_blk_k * cfg::tcN
      + c % cfg::tcN * cfg::b_blk_k + k % cfg::tileK;
}
}
