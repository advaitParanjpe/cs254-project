#include "types.h"
#include <cstdio>
#include <cstdlib>

int main() {
  using namespace vortex;
  auto& platform = SimPlatform::instance();
  auto arb = TxArbiter<uint32_t>::Create("test", ArbiterType::RoundRobin, 2, 1, 0);
  for (uint32_t stall = 0; stall < 32; ++stall) {
    platform.reset();
    auto& output = arb->Outputs[0];
    output.send({99, 0}, 0);
    output.send({99, 0}, 0);
    arb->Inputs[0].send(0, 0);
    arb->Inputs[1].send(1, 0);
    for (uint32_t cycle = 0; cycle <= stall; ++cycle)
      platform.tick();
    output.pop();
    output.pop();
    for (uint32_t expected = 0; expected < 2; ++expected) {
      for (uint32_t timeout = 0; output.empty() && timeout < 8; ++timeout)
        platform.tick();
      if (output.empty() || output.peek().data != expected) {
        std::fprintf(stderr, "FAIL stall=%u expected requester=%u actual=%u\n",
                     stall, expected, output.empty() ? 99 : output.peek().data);
        return EXIT_FAILURE;
      }
      output.pop();
    }
  }
  std::puts("PASSED: round-robin accepted order across 32 stall durations");
  return EXIT_SUCCESS;
}
