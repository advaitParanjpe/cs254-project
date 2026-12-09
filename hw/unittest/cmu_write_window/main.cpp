#include "VVX_cmu_write_window.h"
#include "cmu_write_window.h"
#include <VX_config.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static void check(bool ok, const char* message) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
  }
}
int main() {
  VVX_cmu_write_window rtl;
  vortex::CmuWriteWindow model(VX_CFG_CMU_WRITE_WINDOW);
  std::mt19937 random(12345);
  std::vector<unsigned> responses;
  unsigned writes = 0, reads = 0, completed = 0, max_pending = 0;
  unsigned pair_address = 0;
  bool awaiting_read = false;
  for (unsigned cycle = 0; cycle < 300000; ++cycle) {
    const bool reset = cycle < 3;
    const bool valid = !reset && writes < 500;
    const unsigned address = (writes * 17) % 37;
    const bool ready = random() % 5 != 0;
    auto response = responses.end();
    for (auto it = responses.begin(); it != responses.end(); ++it) {
      if (*it <= cycle && random() % 3 != 0) {
        response = it;
      }
    }
    const bool rsp = response != responses.end();
    rtl.clk = 0; rtl.reset = reset; rtl.write_valid = valid;
    rtl.write_addr = address; rtl.req_ready = ready; rtl.rsp_valid = rsp;
    rtl.eval();
    const auto out = model.outputs(valid, address, ready);
    if (!reset) {
      check(bool(rtl.write_ready) == out.write_ready, "write readiness parity");
      check(bool(rtl.req_valid) == out.request_valid, "request valid parity");
      check(bool(rtl.req_write) == out.request_write, "request type parity");
      check(rtl.req_addr == out.address, "request address parity");
      check(bool(rtl.rsp_ready) == out.response_ready, "response readiness parity");
      check(bool(rtl.empty) == out.empty, "empty parity");
      check(bool(rtl.empty) == (!awaiting_read && reads == completed), "early drain completion");
      if (rsp && rtl.rsp_ready) {
        responses.erase(response);
        ++completed;
      }
      if (rtl.req_valid && ready) {
        if (rtl.req_write) {
          check(!awaiting_read, "write overtook readback");
          check(rtl.req_addr == address, "wrong output address");
          awaiting_read = true;
          pair_address = address;
          ++writes;
        } else {
          check(awaiting_read && rtl.req_addr == pair_address, "readback ordering");
          awaiting_read = false;
          ++reads;
          responses.push_back(cycle + 20 + random() % 100);
        }
      }
      check(reads - completed + unsigned(awaiting_read) <= VX_CFG_CMU_WRITE_WINDOW,
            "window capacity exceeded");
      max_pending = std::max(max_pending, reads - completed);
    }
    model.tick(reset, valid, address, ready, rsp);
    rtl.clk = 1; rtl.eval();
    if (completed == 500) {
      check(writes == 500 && reads == 500 && !awaiting_read, "lost output");
      check(max_pending == VX_CFG_CMU_WRITE_WINDOW, "window never filled");
      std::printf("PASS: window=%d writes=%u cycles=%u outstanding=%u\n",
                  VX_CFG_CMU_WRITE_WINDOW, writes, cycle, max_pending);
      return 0;
    }
  }
  check(false, "timeout");
}
