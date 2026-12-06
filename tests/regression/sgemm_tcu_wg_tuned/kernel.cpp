// sgemm_tcu_wg_tuned — tuned Hopper-style WGMMA (SS) GEMM for the CMU
// comparison (docs/proposals/cmu_design.md 7.2). Differences from
// sgemm_tcu_wg_dxa, which stays as the stock reference:
//
//  * One CTA of WM x WN warps per core sharing each staged tile. With
//    ISSUE_WIDTH = 1 a WGMMA group is a single warp, so every warp issues its
//    own WGMMA on its 8 x 16 slice; the CTA tile is (WM*8) x (WN*16).
//  * KS elements of K per DXA stage (default 64), KS/8 WGMMAs per warp between
//    barriers, double-buffered.
//  * A and B arrive pre-packed by the host: each (row or column tile, K stage)
//    tile is contiguous in global memory in WGMMA's block-major order, so DXA
//    copies it whole instead of scattering one 2-byte element per LMEM write,
//    and an A stripe is fewer tile-buffer reads than row-major A
//    (-DA_ROWMAJOR keeps row-major A for comparison).
//  * Descriptors advance by a constant per K step, so a WGMMA costs few scalar
//    instructions on the single-issue core.

#include "common.h"
#include <vx_spawn2.h>
#include <vx_tensor.h>
#include <vx_intrinsics.h>
#include <vx_dxa.h>
#include <vx_barrier.h>

namespace vt = vortex::tensor;
using ctx = vt::wgmma_context<VX_CFG_NUM_THREADS, vt::ITYPE, vt::OTYPE, false, WGMMA_NRC>;

constexpr uint32_t kDescA = 0;
constexpr uint32_t kDescB = 1;

constexpr uint32_t CTA_M     = WM * ctx::xtileM;
constexpr uint32_t CTA_N     = WN * ctx::xtileN;
constexpr uint32_t A_ELEMS   = CTA_M * KS;                 // A stage, row-major [CTA_M][KS]
constexpr uint32_t B_ELEMS   = KS * CTA_N;                 // B stage, packed
constexpr uint32_t BUF_ELEMS = A_ELEMS + B_ELEMS;
[[maybe_unused]] constexpr uint32_t A_BLK = ctx::xtileM * ctx::tileK;   // one WGMMA's A block
constexpr uint32_t B_BLK     = ctx::tileK * ctx::xtileN;   // one WGMMA's B block
constexpr uint32_t K_STEPS   = KS / ctx::tileK;

static_assert(KS % ctx::tileK == 0, "KS must be a multiple of the WGMMA K");
static_assert(ctx::b_blk_k == ctx::tileK, "one B block per WGMMA K step");

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
  auto pC = reinterpret_cast<ctx::output_t *>(arg->C_addr);
  const uint32_t N = arg->N;
  const uint32_t K = arg->K;

  const uint32_t warp_rank = threadIdx.x / VX_CFG_NUM_THREADS;
  const uint32_t wm = warp_rank % WM;
  const uint32_t wn = warp_rank / WM;

  // CTA swizzle: CTAs are dispatched in blockIdx order, so remap them to
  // walk GROUP_M row tiles down one column tile at a time. CTAs running at
  // the same time then share B tiles, and a group's A row tiles stay in L2
  // while it sweeps the columns. GROUP_M = 1 is plain row-major order.
  uint32_t pid_m = blockIdx.y, pid_n = blockIdx.x;
  if (GROUP_M > 1) {
    const uint32_t num_m = gridDim.y, num_n = gridDim.x;
    const uint32_t bid = blockIdx.y * num_n + blockIdx.x;
    const uint32_t in_group = GROUP_M * num_n;
    const uint32_t first_m = (bid / in_group) * GROUP_M;
    const uint32_t size_m = (num_m - first_m < GROUP_M) ? (num_m - first_m) : GROUP_M;
    pid_m = first_m + (bid % in_group) % size_m;
    pid_n = (bid % in_group) / size_m;
  }

  const uint32_t tile_row = pid_m * CTA_M;
  const uint32_t tile_col = pid_n * CTA_N;
  const uint32_t num_stages = K / KS;
  const uint32_t b_tile0 = pid_n * num_stages;             // packed-B tile of stage 0
#ifndef A_ROWMAJOR
  const uint32_t a_tile0 = pid_m * num_stages;             // packed-A tile of stage 0
#endif

  // Two {A, B} buffers, ping-ponged by XOR toggles kept in registers (see
  // sgemm_tcu_wg_dxa for why arrays or unrolling spill here).
  auto smem = reinterpret_cast<ctx::input_t *>(__local_mem());
  ctx::input_t* A_cur = smem;
  ctx::input_t* B_cur = smem + A_ELEMS;
  const uintptr_t a_tog = reinterpret_cast<uintptr_t>(smem) ^
                          reinterpret_cast<uintptr_t>(smem + BUF_ELEMS);
  const uintptr_t b_tog = reinterpret_cast<uintptr_t>(smem + A_ELEMS) ^
                          reinterpret_cast<uintptr_t>(smem + BUF_ELEMS + A_ELEMS);
  uint32_t bar_cur = get_local_group_id();
  const uint32_t num_bar_warps = get_num_sub_groups();
  constexpr uint32_t kBarTog = 1u << 8;

  ctx::fragment_acc fragC;
  ctx::fill_fragment(fragC, 0);

  const bool is_dxa_warp = (get_sub_group_id() == 0);

  auto load_stage = [&](ctx::input_t* A_smem, ctx::input_t* B_smem,
                        uint32_t bar, uint32_t s) {
    if (is_dxa_warp) {
      vx_barrier_expect_tx(bar, 2);
    #ifdef A_ROWMAJOR
      vx_dxa_issue_2d_wg(kDescA, bar, A_smem, s * KS, tile_row);
    #else
      vx_dxa_issue_2d_wg(kDescA, bar, A_smem, 0, a_tile0 + s);
    #endif
      vx_dxa_issue_2d_wg(kDescB, bar, B_smem, 0, b_tile0 + s);
    }
  };

  // Descriptors: bits 31:16 row stride (0 = block-major), 15:0 LMEM offset.
  // Each K step moves both offsets by a constant.
#ifdef A_ROWMAJOR
  constexpr uint32_t A_STRIDE = KS * sizeof(ctx::input_t);
  constexpr uint32_t A_STEP   = ctx::tileK * sizeof(ctx::input_t);
  const uint32_t a_warp_off   = wm * ctx::xtileM * KS;
#else
  constexpr uint32_t A_STRIDE = 0;
  constexpr uint32_t A_STEP   = WM * A_BLK * sizeof(ctx::input_t);
  const uint32_t a_warp_off   = wm * A_BLK;
#endif
  constexpr uint32_t B_STEP   = WN * B_BLK * sizeof(ctx::input_t);

  auto compute_stage = [&](const ctx::input_t* A_smem, const ctx::input_t* B_smem) {
    uint32_t db = vt::vx_make_smem_desc(B_smem + wn * B_BLK, 0).value;
  #if defined(WGMMA_RS)
    // RS: A through registers, B from shared memory (row-major A only)
    const ctx::input_t* A_warp = A_smem + wm * ctx::xtileM * KS;
    for (uint32_t kk = 0; kk < K_STEPS; ++kk) {
      ctx::fragment_a fragA;
      ctx::load_matrix_sync(fragA, A_warp + kk * ctx::tileK, KS);
      ctx::wgmma_sync(fragC, fragA, vt::smem_matrix_desc{db}, fragC);
      db += B_STEP;
    }
  #else
    uint32_t da = vt::vx_make_smem_desc(A_smem + a_warp_off, A_STRIDE).value;
    #pragma unroll
    for (uint32_t kk = 0; kk < K_STEPS; ++kk) {
      ctx::wgmma_sync(fragC, vt::smem_matrix_desc{da}, vt::smem_matrix_desc{db}, fragC);
      da += A_STEP;
      db += B_STEP;
    }
  #endif
  };

#ifdef CEILING_TEST
  // Measurement only (wrong results): load stage 0 once, then run every
  // stage's WGMMAs from it with no DXA or barriers, to find the cycles the
  // core and tensor unit need on their own.
  load_stage(A_cur, B_cur, bar_cur, 0);
  vx_barrier(bar_cur, num_bar_warps);
  for (uint32_t s = 0; s < num_stages; ++s) {
    compute_stage(A_cur, B_cur);
  }
  (void)a_tog; (void)b_tog; (void)kBarTog;
#else
  // Stage s+1 into the other buffer, wait for stage s, compute it, release it.
  load_stage(A_cur, B_cur, bar_cur, 0);
  for (uint32_t s = 0; s < num_stages; ++s) {
    if (s + 1 < num_stages) {
      load_stage(reinterpret_cast<ctx::input_t*>(reinterpret_cast<uintptr_t>(A_cur) ^ a_tog),
                 reinterpret_cast<ctx::input_t*>(reinterpret_cast<uintptr_t>(B_cur) ^ b_tog),
                 bar_cur ^ kBarTog, s + 1);
    }
    vx_barrier(bar_cur, num_bar_warps);   // stage s landed
    compute_stage(A_cur, B_cur);
    if (s + 2 < num_stages) {
      vx_barrier(bar_cur, num_bar_warps); // all readers done: buffer may restage
    }
    A_cur = reinterpret_cast<ctx::input_t*>(reinterpret_cast<uintptr_t>(A_cur) ^ a_tog);
    B_cur = reinterpret_cast<ctx::input_t*>(reinterpret_cast<uintptr_t>(B_cur) ^ b_tog);
    bar_cur ^= kBarTog;
  }
#endif

  auto pTileC = pC + (tile_row + wm * ctx::xtileM) * N + tile_col + wn * ctx::xtileN;
  ctx::store_matrix_sync(pTileC, fragC, N);
}
