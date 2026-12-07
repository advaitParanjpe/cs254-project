#include <vx_spawn2.h>
#include <vx_tensor.h>
#include <vx_intrinsics.h>
#include "common.h"
#include "activation.h"

namespace vt = vortex::tensor;
using ctx = vt::wmma_context<VX_CFG_NUM_THREADS, vt::fp16, vt::fp32>;
static_assert(128 % ctx::tileM == 0 && 64 % ctx::tileN == 0 && 64 % ctx::tileK == 0,
    "Fused dimensions must be divisible by the TCU tile dimensions");

static void gemm(const ctx::input_t* a, const ctx::input_t* b, float* c,
                 uint32_t m, uint32_t k) {
  const uint32_t columns = 64 / ctx::tileN;
  const uint32_t tiles = ((m + ctx::tileM - 1) / ctx::tileM) * columns;
  for (uint32_t tile = get_sub_group_id(); tile < tiles; tile += VX_CFG_NUM_WARPS) {
    const uint32_t row = (tile / columns) * ctx::tileM;
    const uint32_t col = (tile % columns) * ctx::tileN;
    ctx::fragment_a fa;
    ctx::fragment_b fb;
    ctx::fragment_acc fc;
    ctx::fill_fragment(fc, 0);
    for (uint32_t kb = 0; kb < k; kb += ctx::tileK) {
      ctx::load_matrix_sync(fa, a + row * k + kb, k);
      ctx::load_matrix_sync<vt::row_major>(fb, b + kb * 64 + col, 64);
      ctx::mma_sync(fc, fa, fb, fc);
    }
    ctx::store_matrix_sync(c + row * 64 + col, fc, 64);
  }
  __syncthreads();
}

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
  auto a = reinterpret_cast<const ctx::input_t*>(uintptr_t(arg->a));
  auto b = reinterpret_cast<const ctx::input_t*>(uintptr_t(arg->b));
  auto w = reinterpret_cast<const ctx::input_t*>(uintptr_t(arg->w));
  auto hidden = reinterpret_cast<float*>(uintptr_t(arg->hidden));
  auto activated = reinterpret_cast<uint16_t*>(uintptr_t(arg->activated));
  auto output = reinterpret_cast<float*>(uintptr_t(arg->output));
  auto status = reinterpret_cast<uint32_t*>(uintptr_t(arg->status));
  gemm(a, b, hidden, arg->m, arg->k);
  const uint32_t rows = ((arg->m + ctx::tileM - 1) / ctx::tileM) * ctx::tileM;
  for (uint32_t i = threadIdx.x; i < rows * 64; i += blockDim.x) {
    activated[i] = fused::relu_half(hidden[i]);
  }
  __syncthreads();
  gemm(reinterpret_cast<const ctx::input_t*>(activated), w, output, arg->m, 64);
  if (threadIdx.x == 0) {
    *status = 0;
  }
}
