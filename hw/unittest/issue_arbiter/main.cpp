#include "VVX_issue_arbiter_top.h"
#include "issue_arbiter.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  VVX_issue_arbiter_top rtl;
  constexpr std::array<uint32_t, 6> widths{1, 2, 4, 8, 9, 16};
  std::vector<vortex::IssueArbiter> models;
  for (auto width : widths)
    models.emplace_back(width);
  std::mt19937 random(0x254);
  uint32_t checks = 0;
  for (uint32_t cycle = 0; cycle < 100000; ++cycle) {
    rtl.clk = 0;
    rtl.reset = (cycle % 997 == 0);
    rtl.requests = (cycle % 17 == 0) ? 0 : (cycle % 17 == 1) ? 0xffff : random();
    rtl.ready = (cycle % 31 < 12) && (random() & 1);
    rtl.eval();
    if (!rtl.reset) {
      std::array<bool, 16> requests{};
      for (uint32_t bit = 0; bit < requests.size(); ++bit)
        requests[bit] = (rtl.requests >> bit) & 1;
      for (uint32_t i = 0; i < models.size(); ++i) {
        auto selected = models[i].select(requests);
        uint32_t expected = selected == uint32_t(-1) ? 0 : 1u << selected;
        uint32_t actual = (rtl.grants[i / 2] >> ((i % 2) * 16)) & 0xffff;
        if (actual != expected) {
          std::fprintf(stderr, "FAIL cycle=%u width=%u requests=%04x ready=%u RTL=%04x SimX=%04x\n",
                       cycle, widths[i], rtl.requests, rtl.ready, actual, expected);
          return EXIT_FAILURE;
        }
        if (rtl.ready && expected)
          models[i].accept(selected);
        ++checks;
      }
    } else {
      for (auto& model : models)
        model.reset();
    }
    rtl.clk = 1;
    rtl.eval();
  }
  std::printf("PASSED: %u RTL/SimX issue-arbiter checks\n", checks);
  return EXIT_SUCCESS;
}
