#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include <vx_dxa.h>
#include <vx_cmu.h>
#include "common.h"
#include "activation.h"

namespace cmu = vortex::cmu;

static void gemm(kernel_arg_t* arg, uint32_t stage, volatile uint32_t* error) {
  const uint32_t tid = threadIdx.x;
  const uint32_t tiles = stage ? 1 : arg->k / 64;
  for (uint32_t kb = 0; kb < tiles; ++kb) {
    const uint32_t slot = kb & 1;
    if (tid == 0) {
      cmu::descriptor d;
      d.words[VX_CMU_DESC_TAG] = stage * 0x10000 + kb;
      d.words[VX_CMU_DESC_SLOT] = slot;
      d.words[VX_CMU_DESC_M] = arg->m;
#if VX_CFG_CMU_PREFETCH_ENABLED
      *error = cmu::prefetch(slot, arg->m);
#else
      *error = cmu::wait(cmu::submit(VX_CMU_OP_LOAD, d));
#endif
#if VX_CFG_CMU_EPILOGUE_ENABLED
      if (stage && !*error) {
        cmu::descriptor d;
        d.words[VX_CMU_DESC_SLOT] = slot;
        d.words[VX_CMU_DESC_M] = arg->m;
        d.words[VX_CMU_DESC_DST_LO] = uint32_t(arg->activated);
        d.words[VX_CMU_DESC_DST_HI] = uint32_t(arg->activated >> 32);
        d.words[VX_CMU_DESC_STRIDE] = 128;
        *error = cmu::wait(cmu::submit(VX_CMU_OP_EPILOGUE, d));
      }
#endif
    }
    __syncthreads();
    if (*error) {
      return;
    }
    if (get_sub_group_id() == 0) {
      if (stage == 0) {
        vx_dxa_issue_2d_wg(0, 0, cmu::operand_address(slot, false), kb * 64, 0);
        vx_dxa_issue_2d_wg(1, 0, cmu::operand_address(slot, true), 0, kb * 64);
      } else {
#if !VX_CFG_CMU_EPILOGUE_ENABLED
        vx_dxa_issue_2d_wg(2, 0, cmu::operand_address(slot, false), 0, 0);
#endif
        vx_dxa_issue_2d_wg(3, 0, cmu::operand_address(slot, true), 0, 0);
      }
    }
    if (tid == 0) {
      cmu::descriptor d;
      d.words[VX_CMU_DESC_TAG] = stage * 0x10000 + 0x2000 + kb;
      d.words[VX_CMU_DESC_SLOT] = slot;
      d.words[VX_CMU_DESC_M] = arg->m;
      d.words[VX_CMU_DESC_ACCUMULATE] = kb != 0;
      cmu::submit(VX_CMU_OP_COMPUTE, d);
    }
    __syncthreads();
  }
  if (tid == 0) {
    const uint64_t dst = stage ? arg->output : arg->hidden;
    cmu::descriptor d;
    d.words[VX_CMU_DESC_TAG] = stage * 0x10000 + 0x3000;
    d.words[VX_CMU_DESC_M] = arg->m;
    d.words[VX_CMU_DESC_NCHUNKS] = 4;
    d.words[VX_CMU_DESC_DST_LO] = uint32_t(dst);
    d.words[VX_CMU_DESC_DST_HI] = uint32_t(dst >> 32);
    d.words[VX_CMU_DESC_STRIDE] = 64 * sizeof(float);
    cmu::submit(VX_CMU_OP_STORE, d);
    *error = cmu::fence();
  }
  __syncthreads();
}

__kernel void kernel_main(kernel_arg_t* arg) {
  auto error = reinterpret_cast<volatile uint32_t*>(__local_mem());
  auto status = reinterpret_cast<uint32_t*>(uintptr_t(arg->status));
#if !VX_CFG_CMU_EPILOGUE_ENABLED
  auto hidden = reinterpret_cast<const float*>(uintptr_t(arg->hidden));
  auto activated = reinterpret_cast<uint16_t*>(uintptr_t(arg->activated));
#endif
  if (threadIdx.x == 0) {
    *error = cmu::read(VX_CMU_REG_VERSION) == VX_CMU_ABI_VERSION ? 0 : 0x100;
  }
  __syncthreads();
  if (!*error) {
    gemm(arg, 0, error);
  }
  if (!*error) {
#if !VX_CFG_CMU_EPILOGUE_ENABLED
    for (uint32_t i = threadIdx.x; i < arg->m * 64; i += blockDim.x) {
      activated[i] = fused::relu_half(hidden[i]);
    }
    __syncthreads();
    // DXA bypasses L1: publish all SIMT stores before transferring ownership.
    if (threadIdx.x == 0) {
      *error = cmu::fence();
    }
    __syncthreads();
#endif
    if (!*error) {
      gemm(arg, 1, error);
    }
  }
  if (threadIdx.x == 0) {
    *status = *error | cmu::read(VX_CMU_REG_ERROR);
  }
}
