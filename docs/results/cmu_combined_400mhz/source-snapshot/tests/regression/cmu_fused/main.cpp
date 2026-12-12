#include <vortex.h>
#if defined(FUSED_WGMMA)
#include "layout.h"
#include <dxa.h>
#elif defined(FUSED_TCU)
#include <tensor_cfg.h>
#else
#include <dxa.h>
#endif
#include "common.h"
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <unistd.h>

#define CHECK(expr) do { \
  int result = (expr); \
  if (result) { \
    std::fprintf(stderr, "FAIL: %s returned %d\n", #expr, result); \
    std::exit(1); \
  } \
} while (0)

static float value(uint32_t row, uint32_t col, uint32_t seed) {
  return (int((row * 7 + col * 3 + row * col + seed) % 7) - 3) * 0.125f;
}

static uint16_t half(float x) {
  _Float16 h = _Float16(x);
  uint16_t bits;
  std::memcpy(&bits, &h, sizeof(bits));
  return bits;
}

int main(int argc, char** argv) {
  kernel_arg_t arg{};
  arg.m = 16;
  arg.k = 64;
  int opt;
  while ((opt = getopt(argc, argv, "m:k:")) != -1) {
    if (opt == 'm') {
      arg.m = std::atoi(optarg);
    } else if (opt == 'k') {
      arg.k = std::atoi(optarg);
    } else {
      return 1;
    }
  }
  if (!arg.m || arg.m > 128 || !arg.k || arg.k % 64 || arg.k > 4096) {
    std::fprintf(stderr, "M must be 1..128; K must be a multiple of 64 up to 4096\n");
    return 1;
  }
#ifdef FUSED_WGMMA
  const char* backend = "WGMMA";
  const uint32_t storage_rows = ((arg.m + fused_wg::rows - 1) / fused_wg::rows) * fused_wg::rows;
#elif defined(FUSED_TCU)
  const char* backend = "TCU";
  using cfg = vortex::tensor::wmma_config_t<VX_CFG_NUM_THREADS,
      vortex::tensor::fp32, vortex::tensor::fp32>;
  const uint32_t storage_rows = ((arg.m + cfg::tileM - 1) / cfg::tileM) * cfg::tileM;
#else
  const char* backend = "CMU";
  const uint32_t storage_rows = arg.m;
#endif
  std::printf("%s fused MLP: M=%u K=%u hidden=64 N=64, ReLU and FP16 intermediate\n", backend, arg.m, arg.k);
#if !defined(FUSED_WGMMA) && !defined(FUSED_TCU) && VX_CFG_CMU_EPILOGUE_ENABLED
  std::printf("Logical intermediate global-memory payload: %u bytes (FP32 and FP16 validation stores, local activation)\n",
      arg.m * 64 * 6);
#else
  std::printf("Logical intermediate global-memory payload: %u bytes (FP32 store/read, FP16 store/read)\n",
      arg.m * 64 * 12);
#endif
  std::printf("Materialized intermediate rows: %u, payload: %u bytes\n",
      storage_rows, storage_rows * 64 *
#ifdef FUSED_WGMMA
      10);
#elif !defined(FUSED_TCU) && VX_CFG_CMU_EPILOGUE_ENABLED
      6);
#else
      12);
#endif
  vx_device_h dev = nullptr;
  vx_queue_h queue = nullptr;
  CHECK(vx_device_open(0, &dev));
  vx_queue_info_t qi = {sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0};
  CHECK(vx_queue_create(dev, &qi, &queue));
  std::array<vx_buffer_h, 7> buffers{};
  std::array<uint64_t*, 7> addresses = {&arg.a, &arg.b, &arg.w, &arg.hidden,
      &arg.activated, &arg.output, &arg.status};
  const uint32_t count = arg.m * 64;
  const uint32_t storage_count = storage_rows * 64;
  std::array<uint64_t, 7> sizes = {uint64_t(storage_rows) * arg.k * 2, uint64_t(arg.k) * 64 * 2,
      64 * 64 * 2, uint64_t(storage_count) * 4, uint64_t(storage_count) * 2, uint64_t(storage_count) * 4, 4};
  for (uint32_t i = 0; i < buffers.size(); ++i) {
    CHECK(vx_buffer_create(dev, sizes[i], VX_MEM_READ_WRITE | VX_MEM_PHYS, &buffers[i]));
    CHECK(vx_buffer_address(buffers[i], addresses[i]));
  }
  std::vector<uint16_t> a(storage_rows * arg.k, 0), b(arg.k * 64);
  for (uint32_t r = 0; r < arg.m; ++r) {
    for (uint32_t k = 0; k < arg.k; ++k) {
      a[r * arg.k + k] = half(value(r, k, 1));
    }
  }
  for (uint32_t k = 0; k < arg.k; ++k) {
    for (uint32_t n = 0; n < 64; ++n) {
      b[k * 64 + n] = half(value(k, n, 2));
    }
  }
  std::vector<uint16_t> w(64 * 64), activated(storage_count, 0xffff);
  for (uint32_t k = 0; k < 64; ++k) {
    for (uint32_t n = 0; n < 64; ++n) {
      w[k * 64 + n] = half(value(k, n, 3));
    }
  }
#ifdef FUSED_WGMMA
  auto packed_a = a, packed_b = b, packed_w = w;
  for (uint32_t r = 0; r < storage_rows; ++r) {
    for (uint32_t k = 0; k < arg.k; ++k) {
      const uint32_t tile = r / fused_wg::rows * (arg.k / 64) + k / 64;
      packed_a[tile * fused_wg::a_elements + fused_wg::a_index(r % fused_wg::rows, k % 64)] = a[r * arg.k + k];
    }
  }
  for (uint32_t k = 0; k < arg.k; ++k) {
    for (uint32_t n = 0; n < 64; ++n) {
      packed_b[k / 64 * fused_wg::b_elements + fused_wg::b_index(k % 64, n)] = b[k * 64 + n];
      if (k < 64) {
        packed_w[fused_wg::b_index(k, n)] = w[k * 64 + n];
      }
    }
  }
  a.swap(packed_a);
  b.swap(packed_b);
  w.swap(packed_w);
#endif
  std::vector<float> hidden(storage_count, -999), output(storage_count, -998);
  uint32_t status = 0xdeadbeef;
  std::array<void*, 7> host = {a.data(), b.data(), w.data(), hidden.data(),
      activated.data(), output.data(), &status};
  for (uint32_t i = 0; i < buffers.size(); ++i) {
    CHECK(vx_enqueue_write(queue, buffers[i], 0, host[i], sizes[i], 0, nullptr, nullptr));
  }
#ifdef FUSED_WGMMA
  CHECK(vortex::dxa::program_2d(dev, 0, arg.a, fused_wg::a_elements,
      storage_rows / fused_wg::rows * (arg.k / 64), fused_wg::a_elements * 2,
      fused_wg::a_elements, 1, 2));
  CHECK(vortex::dxa::program_2d(dev, 1, arg.b, fused_wg::b_elements,
      arg.k / 64, fused_wg::b_elements * 2, fused_wg::b_elements, 1, 2));
  CHECK(vortex::dxa::program_2d(dev, 3, arg.w, fused_wg::b_elements,
      1, fused_wg::b_elements * 2, fused_wg::b_elements, 1, 2));
#elif !defined(FUSED_TCU)
  CHECK(vortex::dxa::program_2d(dev, 0, arg.a, arg.k, arg.m, arg.k * 2, 64, arg.m, 2));
  CHECK(vortex::dxa::program_2d(dev, 1, arg.b, 64, arg.k, 64 * 2, 64, 64, 2));
  CHECK(vortex::dxa::program_2d(dev, 2, arg.activated, 64, arg.m, 64 * 2, 64, arg.m, 2));
  CHECK(vortex::dxa::program_2d(dev, 3, arg.w, 64, 64, 64 * 2, 64, 64, 2));

#endif

  vx_module_h module = nullptr;
  vx_kernel_h kernel = nullptr;
  CHECK(vx_module_load_file(dev, "kernel.vxbin", &module));
  CHECK(vx_module_get_kernel(module, "main", &kernel));
  vx_launch_info_t li{};
  li.struct_size = sizeof(li);
  li.kernel = kernel;
  li.args_host = &arg;
  li.args_size = sizeof(arg);
  li.ndim = 1;
  li.grid_dim[0] = 1;
  li.block_dim[0] = VX_CFG_NUM_THREADS * VX_CFG_NUM_WARPS;
#ifdef FUSED_WGMMA
  li.grid_dim[0] = storage_rows / fused_wg::rows;
  li.lmem_size = fused_wg::local_bytes;
#else
  li.lmem_size = 1024;
#endif
  vx_event_h launch = nullptr, done = nullptr;
  CHECK(vx_enqueue_launch(queue, &li, 0, nullptr, &launch));
  for (uint32_t i = 3; i < buffers.size(); ++i) {
    CHECK(vx_enqueue_read(queue, host[i], buffers[i], 0, sizes[i], 1, &launch,
        i == 6 ? &done : nullptr));
  }
  CHECK(vx_event_wait_value(done, 1, VX_TIMEOUT_INFINITE));
  uint32_t errors = status ? 1 : 0;
  if (status) {
    std::fprintf(stderr, "Device status: 0x%x\n", status);
  }
  std::vector<float> relu(count);
  for (uint32_t r = 0; r < arg.m; ++r) {
    for (uint32_t n = 0; n < 64; ++n) {
      float sum = 0;
      for (uint32_t k = 0; k < arg.k; ++k) {
        sum = std::fma(value(r, k, 1), value(k, n, 2), sum);
      }
      const uint32_t i = r * 64 + n;
      relu[i] = float(_Float16(sum > 0.0f ? sum : 0.0f));
      if (hidden[i] != sum || activated[i] != half(relu[i])) {
        if (errors < 12) {
          std::fprintf(stderr, "hidden[%u,%u]: expected=%g actual=%g, FP16 expected=%04x actual=%04x\n",
              r, n, sum, hidden[i], half(relu[i]), activated[i]);
        }
        ++errors;
      }
    }
  }
  for (uint32_t r = 0; r < arg.m; ++r) {
    for (uint32_t n = 0; n < 64; ++n) {
      float sum = 0;
      for (uint32_t k = 0; k < 64; ++k) {
        sum = std::fma(relu[r * 64 + k], value(k, n, 3), sum);
      }
      if (output[r * 64 + n] != sum) {
        if (errors < 12) {
          std::fprintf(stderr, "output[%u,%u]: expected=%g actual=%g\n", r, n, sum, output[r * 64 + n]);
        }
        ++errors;
      }
    }
  }
  for (uint32_t i = count; i < storage_count; ++i) {
    if (hidden[i] != 0 || activated[i] != half(0) || output[i] != 0) {
      if (errors < 12) {
        std::fprintf(stderr, "Nonzero padded element %u\n", i);
      }
      ++errors;
    }
  }
  CHECK(vx_event_release(done));
  CHECK(vx_event_release(launch));
  CHECK(vx_kernel_release(kernel));
  CHECK(vx_module_release(module));
  for (auto buffer : buffers) {
    CHECK(vx_buffer_release(buffer));
  }
  CHECK(vx_queue_release(queue));
  vx_device_dump_perf(dev, stdout);
  CHECK(vx_device_release(dev));
  std::printf("%s: %u output elements, %u errors\n", errors ? "FAILED" : "PASSED", arg.m * 64, errors);
  return errors ? 1 : 0;
}
