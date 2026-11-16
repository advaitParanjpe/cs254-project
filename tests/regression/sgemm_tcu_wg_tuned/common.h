#ifndef _SGEMM_TCU_WG_TUNED_COMMON_H_
#define _SGEMM_TCU_WG_TUNED_COMMON_H_

#include <stdint.h>

#ifndef WGMMA_NRC
  #define WGMMA_NRC 8
#endif

#ifndef ITYPE
#define ITYPE fp16
#endif

#ifndef OTYPE
#define OTYPE fp32
#endif

// Tuning knobs (cmu_design.md 7.2).
#ifndef KS
#define KS 64   // K elements per DXA stage
#endif
#ifndef WM
#define WM 4    // warps per CTA along M (8 rows each)
#endif
#ifndef WN
#define WN 2    // warps per CTA along N (16 columns each)
#endif
#ifndef GROUP_M
#define GROUP_M 8  // CTA swizzle group (row tiles per column sweep); 1 = off
#endif

typedef struct {
  uint32_t M, N, K;
  uint64_t A_addr;
  uint64_t B_addr;
  uint64_t C_addr;
} kernel_arg_t;

#endif
