#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include <vx_dxa.h>
#include <vx_barrier.h>
#include <vx_cmu.h>
#include "common.h"

static void compute(kernel_arg_t* arg) {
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
    if (get_sub_group_id() == 0) {
      vx_dxa_issue_2d_wg(0, 0, cmu::operand_address(slot, false), kb * 64, 0);
      vx_dxa_issue_2d_wg(1, 0, cmu::operand_address(slot, true), 0, kb * 64);
    }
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
  if (get_sub_group_id() == 0) {
    bar.expect_tx(1);
    vx_dxa_issue_2d_wg(2, bar.id(), const_cast<uint32_t*>(local), 0, 0);
  }
  bar.arrive_and_wait();
  for (uint32_t i = tid; i < 64; i += blockDim.x) {
    roundtrip[i] = local[i];
  }
  if (tid == 0) {
    *status = cmu::read(VX_CMU_REG_ERROR);
  }
}

__kernel void kernel_main(kernel_arg_t* arg) {
  if (arg->peers == 1) {
    compute(arg);
    return;
  }

  namespace cmu = vortex::cmu;
  const uint32_t tid = threadIdx.x;
  const uint32_t cid = vx_core_id();
  const uint32_t count = arg->m * 64;
  auto c = reinterpret_cast<volatile float*>(uintptr_t(arg->c));
  auto local = reinterpret_cast<volatile uint32_t*>(__local_mem());
  auto error = local + 128;
  vortex::gbarrier handoff(1, arg->peers);

  for (uint32_t owner = 0; owner < arg->peers; ++owner) {
    kernel_arg_t output = *arg;
    // Different reduction lengths make a previous round's cached result detectable.
    if (owner + 1 != arg->peers) {
      output.k = 64 * (1 + owner % (arg->k / 64));
    }
    const uint32_t sample = owner * arg->peers + cid;
    output.mirror += uint64_t(sample) * count * sizeof(float);
    output.roundtrip += uint64_t(sample) * 64 * sizeof(float);
    output.status += uint64_t(sample) * status_stride * sizeof(uint32_t);
    auto mirror = reinterpret_cast<float*>(uintptr_t(output.mirror));
    auto roundtrip = reinterpret_cast<uint32_t*>(uintptr_t(output.roundtrip));
    auto status = reinterpret_cast<uint32_t*>(uintptr_t(output.status));

    // Disjoint rows avoid dirty false sharing while CPUs own the output.
    for (uint32_t row = cid; row < arg->m; row += arg->peers) {
      for (uint32_t col = tid; col < 64; col += blockDim.x) {
        c[row * 64 + col] = -1000.0f - owner;
      }
    }
    __syncthreads();
    if (tid == 0) {
      *error = cmu::fence();
      *status = *error;
    }
    __syncthreads();
    handoff.arrive_and_wait();
    // Retain clean aliases on every consumer before the external write.
    for (uint32_t i = tid; i < count; i += blockDim.x) {
      mirror[i] = c[i];
    }
    handoff.arrive_and_wait();

    if (cid == owner) {
      compute(&output);
    }
    handoff.arrive_and_wait();
    if (tid == 0) {
      *error = cmu::fence();
      *status |= *error;
    }
    __syncthreads();
    for (uint32_t i = tid; i < count; i += blockDim.x) {
      mirror[i] = c[i];
    }
    vortex::barrier readback(0);
    if (get_sub_group_id() == 0) {
      readback.expect_tx(1);
      vx_dxa_issue_2d_wg(2, readback.id(), const_cast<uint32_t*>(local), 0, 0);
    }
    readback.arrive_and_wait();
    for (uint32_t i = tid; i < 64; i += blockDim.x) {
      roundtrip[i] = local[i];
    }
    // No CPU may overwrite C while another consumer is still reading it.
    handoff.arrive_and_wait();
  }
}
