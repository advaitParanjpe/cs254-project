#include "memory.h"
#include <dram_sim.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace vortex;

// Deterministic row misses/hits complete out of order, independently of RAM data.
class DramSim::Impl {
public:
  struct Request {
    uint64_t due;
    ResponseCallback callback;
    void* arg;
  };
  uint64_t cycle = 0;
  std::vector<Request> pending;
};

DramSim::DramSim(uint32_t, uint32_t, float) : impl_(new Impl) {}
DramSim::~DramSim() { delete impl_; }
void DramSim::reset() {}
void DramSim::tick() {
  ++impl_->cycle;
  for (auto it = impl_->pending.begin(); it != impl_->pending.end();) {
    if (it->due <= impl_->cycle && it->callback(it->arg))
      it = impl_->pending.erase(it);
    else
      ++it;
  }
}
void DramSim::send_request(uint64_t addr, bool, ResponseCallback callback, void* arg) {
  impl_->pending.push_back({impl_->cycle + (addr == 0 ? 60 : 3), callback, arg});
}

static void require(bool condition, const char* message) {
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(EXIT_FAILURE);
  }
}

int main() {
  auto& platform = SimPlatform::instance();
  auto memory = Memory::Create("memory", Memory::Config{2, 1, 64, 1});
  for (bool write_head : {false, true}) {
    for (uint32_t stall : {0u, 32u, 96u}) {
      platform.reset();
      uint32_t sent = 0;
      std::vector<uint64_t> received;
      for (uint32_t cycle = 0; cycle < 240; ++cycle) {
        if (sent < 5 && !memory->mem_req_in[0].full()) {
          MemReq req;
          // Only tag 2 uses bank 1; it must bypass bank 0's cold head.
          req.addr = sent == 2 ? 64 : sent * 128;
          req.tag = sent;
          if (sent == 0 && write_head)
            req.op = MemOp::ST;
          memory->mem_req_in[0].send(req, 0);
          ++sent;
        }
        platform.tick();
        auto& output = memory->mem_rsp_out[0];
        if (cycle >= stall && !output.empty()) {
          received.push_back(output.peek().tag);
          output.pop();
        }
      }
      const std::vector<uint64_t> expected = write_head
          ? std::vector<uint64_t>{2, 1, 3, 4}
          : std::vector<uint64_t>{2, 0, 1, 3, 4};
      require(received == expected, "response order, write retirement, or bank independence");
    }
  }
  // A reset cancels delivery, while delayed DRAM callbacks may still arrive.
  platform.reset();
  MemReq req;
  req.addr = 0;
  memory->mem_req_in[0].send(req, 0);
  for (uint32_t cycle = 0; cycle < 12; ++cycle)
    platform.tick();
  platform.reset();
  for (uint32_t cycle = 0; cycle < 100; ++cycle) {
    platform.tick();
    require(memory->mem_rsp_out[0].empty(), "response from before reset escaped");
  }
  std::puts("PASSED: per-bank response ordering, writes, backpressure, and reset");
  return EXIT_SUCCESS;
}
