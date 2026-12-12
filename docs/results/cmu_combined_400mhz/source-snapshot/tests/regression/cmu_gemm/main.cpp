#include <vortex.h>
#include <dxa.h>
#include "common.h"
#include <array>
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

static int value(uint32_t row, uint32_t col, uint32_t seed) {
  return int((row * 7 + col * 3 + seed) % 7) - 3;
}

static uint16_t half(int x) {
  static constexpr uint16_t enc[] = {0x0000, 0x3c00, 0x4000, 0x4200};
  return enc[std::abs(x)] | (x < 0 ? 0x8000 : 0);
}

int main(int argc, char** argv) {
  kernel_arg_t arg{};
  arg.m = 16;
  arg.k = 64;
  arg.peers = 1;
  int opt;
  while ((opt = getopt(argc, argv, "m:k:p:")) != -1) {
    if (opt == 'm') {
      arg.m = std::atoi(optarg);
    } else if (opt == 'k') {
      arg.k = std::atoi(optarg);
    } else if (opt == 'p') {
      arg.peers = std::atoi(optarg);
    } else {
      return 1;
    }
  }
  if (!arg.m || arg.m > 128 || !arg.k || arg.k % 64 || arg.k > 4096) {
    std::fprintf(stderr, "M must be 1..128; K must be a multiple of 64 up to 4096\n");
    return 1;
  }
  if (arg.peers != 1 && (arg.peers != VX_CFG_NUM_CORES
      || arg.peers != VX_CFG_SOCKET_SIZE
      || VX_CFG_NUM_CLUSTERS != 1 || arg.m < arg.peers)) {
    std::fprintf(stderr, "Multicore mode needs one socket, M >= peers, and peers == cores == socket size\n");
    return 1;
  }
  if (!arg.peers) {
    return 1;
  }
  const uint32_t samples = arg.peers * arg.peers;
  std::printf("CMU ownership: %u cores, %u producer/consumer samples\n", arg.peers, samples);
  std::printf("CMU GEMM: M=%u N=64 K=%u, stale CPU aliases and DXA readback\n", arg.m, arg.k);
  vx_device_h dev = nullptr;
  vx_queue_h queue = nullptr;
  CHECK(vx_device_open(0, &dev));
  vx_queue_info_t qi = {sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0};
  CHECK(vx_queue_create(dev, &qi, &queue));
  std::array<vx_buffer_h, 6> buffers{};
  std::array<uint64_t*, 6> addresses = {&arg.a, &arg.b, &arg.c, &arg.mirror, &arg.roundtrip, &arg.status};
  std::array<uint64_t, 6> sizes = {uint64_t(arg.m) * arg.k * 2, uint64_t(arg.k) * 64 * 2,
      uint64_t(arg.m) * 64 * 4, uint64_t(arg.m) * 64 * 4 * samples, uint64_t(64) * 4 * samples, uint64_t(4) * status_stride * samples};
  for (uint32_t i = 0; i < buffers.size(); ++i) {
    CHECK(vx_buffer_create(dev, sizes[i], VX_MEM_READ_WRITE | VX_MEM_PHYS, &buffers[i]));
    CHECK(vx_buffer_address(buffers[i], addresses[i]));
  }
  std::vector<uint16_t> a(arg.m * arg.k), b(arg.k * 64);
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
  std::vector<float> c(arg.m * 64, -999), mirror(c.size() * samples, -998), roundtrip(64 * samples, -997);
  std::vector<uint32_t> status(status_stride * samples, 0xdeadbeef);
  std::array<void*, 6> host = {a.data(), b.data(), c.data(), mirror.data(), roundtrip.data(), status.data()};
  for (uint32_t i = 0; i < buffers.size(); ++i) {
    CHECK(vx_enqueue_write(queue, buffers[i], 0, host[i], sizes[i], 0, nullptr, nullptr));
  }
  CHECK(vortex::dxa::program_2d(dev, 0, arg.a, arg.k, arg.m, arg.k * 2, 64, arg.m, 2));
  CHECK(vortex::dxa::program_2d(dev, 1, arg.b, 64, arg.k, 64 * 2, 64, 64, 2));
  CHECK(vortex::dxa::program_2d(dev, 2, arg.c, 64, arg.m, 64 * 4, 64, 1, 4));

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
  li.grid_dim[0] = arg.peers;
  li.block_dim[0] = VX_CFG_NUM_THREADS * (arg.peers > 1 ? VX_CFG_NUM_WARPS : 1);
  li.lmem_size = 1024;
  vx_event_h launch = nullptr, done = nullptr;
  CHECK(vx_enqueue_launch(queue, &li, 0, nullptr, &launch));
  for (uint32_t i = 2; i < buffers.size(); ++i) {
    CHECK(vx_enqueue_read(queue, host[i], buffers[i], 0, sizes[i], 1, &launch,
        i == 5 ? &done : nullptr));
  }
  CHECK(vx_event_wait_value(done, 1, VX_TIMEOUT_INFINITE));
  uint32_t errors = 0;
  for (uint32_t sample = 0; sample < samples; ++sample) {
    if (status[sample * status_stride]) {
      ++errors;
      std::fprintf(stderr, "CMU sample %u status: 0x%x\n", sample, status[sample * status_stride]);
    }
  }
  for (uint32_t r = 0; r < arg.m; ++r) {
    for (uint32_t n = 0; n < 64; ++n) {
      float expected = 0;
      for (uint32_t k = 0; k < arg.k; ++k) {
        expected += value(r, k, 1) * value(k, n, 2);
      }
      auto i = r * 64 + n;
      if (c[i] != expected) {
        if (errors < 12) {
          std::fprintf(stderr, "[%u,%u] expected=%g C=%g\n", r, n, expected, c[i]);
        }
        ++errors;
      }
      for (uint32_t sample = 0; sample < samples; ++sample) {
        uint32_t owner = sample / arg.peers;
        uint32_t reduction = owner + 1 == arg.peers ? arg.k : 64 * (1 + owner % (arg.k / 64));
        float sample_expected = 0;
        for (uint32_t k = 0; k < reduction; ++k) {
          sample_expected += value(r, k, 1) * value(k, n, 2);
        }
        float cpu = mirror[sample * c.size() + i];
        float dxa = roundtrip[sample * 64 + n];
        if (cpu != sample_expected || (r == 0 && dxa != sample_expected)) {
          if (errors < 12) {
            std::fprintf(stderr, "sample=%u [%u,%u] expected=%g CPU=%g DXA=%g\n",
                sample, r, n, sample_expected, cpu, dxa);
          }
          ++errors;
        }
      }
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
