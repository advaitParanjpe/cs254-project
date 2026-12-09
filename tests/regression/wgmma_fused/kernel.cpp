#include <vx_spawn2.h>
#include <vx_tensor.h>
#include <vx_intrinsics.h>
#include <vx_dxa.h>
#include "common.h"
#include "activation.h"
#include "layout.h"

namespace vt = vortex::tensor;
namespace fw = fused_wg;
using ctx = vt::wgmma_context<VX_CFG_NUM_THREADS, vt::fp16, vt::fp32, false, 32>;

static void gemm(kernel_arg_t* arg, bool second) {
  auto smem = reinterpret_cast<ctx::input_t*>(__local_mem());
  auto a = smem;
  auto b = smem + fw::a_elements;
  const uintptr_t a_toggle = uintptr_t(a) ^ uintptr_t(a + fw::buffer_elements);
  const uintptr_t b_toggle = uintptr_t(b) ^ uintptr_t(b + fw::buffer_elements);
  const uint32_t warp = get_sub_group_id();
  const uint32_t wm = warp % 4, wn = warp / 4;
  const uint32_t stages = second ? 1 : arg->k / fw::stage_k;
  uint32_t bar = get_local_group_id();
  ctx::fragment_acc acc;
  ctx::fill_fragment(acc, 0);
  auto load = [&](ctx::input_t* ap, ctx::input_t* bp, uint32_t barrier, uint32_t s) {
    if (warp == 0) {
      vx_barrier_expect_tx(barrier, second ? 1 : 2);
      if (!second) {
        vx_dxa_issue_2d_wg(0, barrier, ap, 0, blockIdx.x * stages + s);
      }
      vx_dxa_issue_2d_wg(second ? 3 : 1, barrier, bp, 0, s);
    }
  };
  load(a, b, bar, 0);
  for (uint32_t s = 0; s < stages; ++s) {
    if (s + 1 < stages) {
      load(reinterpret_cast<ctx::input_t*>(uintptr_t(a) ^ a_toggle),
           reinterpret_cast<ctx::input_t*>(uintptr_t(b) ^ b_toggle), bar ^ 256, s + 1);
    }
    vx_barrier(bar, 8);
    uint32_t da = vt::vx_make_smem_desc(a + wm * ctx::xtileM * ctx::tileK, 0).value;
    uint32_t db = vt::vx_make_smem_desc(b + wn * ctx::xtileN * ctx::tileK, 0).value;
    #pragma unroll
    for (uint32_t kk = 0; kk < fw::stage_k / ctx::tileK; ++kk) {
      ctx::wgmma_sync(acc, vt::smem_matrix_desc{da}, vt::smem_matrix_desc{db}, acc);
      da += 4 * ctx::xtileM * ctx::tileK * sizeof(ctx::input_t);
      db += 2 * ctx::xtileN * ctx::tileK * sizeof(ctx::input_t);
    }
    if (s + 2 < stages) {
      vx_barrier(bar, 8);
    }
    a = reinterpret_cast<ctx::input_t*>(uintptr_t(a) ^ a_toggle);
    b = reinterpret_cast<ctx::input_t*>(uintptr_t(b) ^ b_toggle);
    bar ^= 256;
  }
  auto dst = reinterpret_cast<float*>(uintptr_t(second ? arg->output : arg->hidden));
  ctx::store_matrix_sync(dst + (blockIdx.x * fw::rows + wm * ctx::xtileM) * 64
      + wn * ctx::xtileN, acc, 64);
  __syncthreads();
}

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
  gemm(arg, false);
  auto hidden = reinterpret_cast<const float*>(uintptr_t(arg->hidden));
  auto activated = reinterpret_cast<uint16_t*>(uintptr_t(arg->activated));
  auto local = reinterpret_cast<uint16_t*>(__local_mem());
  for (uint32_t i = threadIdx.x; i < fw::rows * 64; i += blockDim.x) {
    const uint32_t global = blockIdx.x * fw::rows * 64 + i;
    const uint16_t value = fused::relu_half(hidden[global]);
    activated[global] = value;
    local[fw::a_index(i / 64, i % 64)] = value;
  }
  __syncthreads();
  gemm(arg, true);
  if (blockIdx.x == 0 && threadIdx.x == 0) {
    *reinterpret_cast<uint32_t*>(uintptr_t(arg->status)) = 0;
  }
}
