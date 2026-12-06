#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include <vx_dxa.h>
#include <vx_barrier.h>
#include <vx_cmu.h>
#include "common.h"

__kernel void kernel_main(kernel_arg_t* arg) {
  namespace cmu = vortex::cmu;
  const uint32_t tid = threadIdx.x;
  auto local = reinterpret_cast<volatile uint32_t*>(__local_mem());
  auto error = local + 128;
  auto c = reinterpret_cast<volatile float*>(uintptr_t(arg->c));
  auto mirror = reinterpret_cast<float*>(uintptr_t(arg->mirror));
  auto roundtrip = reinterpret_cast<uint32_t*>(uintptr_t(arg->roundtrip));
  auto status = reinterpret_cast<uint32_t*>(uintptr_t(arg->status));

  // Populate clean L1 aliases before the external writer changes C.
  for (uint32_t i = tid; i < arg->m * 64; i += blockDim.x) {
    mirror[i] = c[i];
  }
  if (tid == 0) {
    *error = cmu::read(VX_CMU_REG_VERSION) == VX_CMU_ABI_VERSION ? 0 : 0x100;
  }
  __syncthreads();

  for (uint32_t kb = 0; kb < arg->k / 64; ++kb) {
    uint32_t slot = kb & 1;
    if (tid == 0 && !*error) {
      cmu::descriptor d;
      d.words[VX_CMU_DESC_TAG] = 0x1000 + kb;
      d.words[VX_CMU_DESC_SLOT] = slot;
      d.words[VX_CMU_DESC_M] = arg->m;
      *error = cmu::wait(cmu::submit(VX_CMU_OP_LOAD, d));
    }
    __syncthreads();
    if (*error) {
      if (tid == 0) {
        *status = *error;
      }
      return;
    }
    vx_dxa_issue_2d_wg(0, 0, cmu::operand_address(slot, false), kb * 64, 0);
    vx_dxa_issue_2d_wg(1, 0, cmu::operand_address(slot, true), 0, kb * 64);
    if (tid == 0) {
      cmu::descriptor d;
      d.words[VX_CMU_DESC_TAG] = 0x2000 + kb;
      d.words[VX_CMU_DESC_SLOT] = slot;
      d.words[VX_CMU_DESC_M] = arg->m;
      d.words[VX_CMU_DESC_ACCUMULATE] = kb != 0;
      cmu::submit(VX_CMU_OP_COMPUTE, d);
    }
    __syncthreads();
  }
  if (tid == 0) {
    cmu::descriptor d;
    d.words[VX_CMU_DESC_TAG] = 0x3000;
    d.words[VX_CMU_DESC_M] = arg->m;
    d.words[VX_CMU_DESC_NCHUNKS] = 4;
    d.words[VX_CMU_DESC_DST_LO] = uint32_t(arg->c);
    d.words[VX_CMU_DESC_DST_HI] = uint32_t(arg->c >> 32);
    d.words[VX_CMU_DESC_STRIDE] = 64 * sizeof(float);
    cmu::submit(VX_CMU_OP_STORE, d);
    *error = cmu::fence();
  }
  __syncthreads();
  if (*error) {
    if (tid == 0) {
      *status = *error;
    }
    return;
  }
  for (uint32_t i = tid; i < arg->m * 64; i += blockDim.x) {
    mirror[i] = c[i];
  }

  vortex::barrier bar(0);
  bar.expect_tx(1);
  vx_dxa_issue_2d_wg(2, bar.id(), const_cast<uint32_t*>(local), 0, 0);
  bar.arrive_and_wait();
  for (uint32_t i = tid; i < 64; i += blockDim.x) {
    roundtrip[i] = local[i];
  }
  if (tid == 0) {
    *status = cmu::read(VX_CMU_REG_ERROR);
  }
}
