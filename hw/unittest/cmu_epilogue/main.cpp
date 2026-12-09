#include "VVX_cmu_epilogue.h"
#include "cmu_epilogue.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

static void check(bool ok, const char* message) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
  }
}
static uint16_t reference(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  _Float16 h = _Float16(f > 0.0f ? f : 0.0f);
  uint16_t result;
  std::memcpy(&result, &h, 2);
  return result;
}
int main() {
  VVX_cmu_epilogue rtl;
  vortex::CmuEpilogue model;
  std::mt19937 rng(254);
  unsigned numerical = 0, cycles = 0;
  const std::array<uint32_t, 25> edges = {0, 0x80000000u, 0xbf800000u,
    0xff800000u, 0x7f800000u, 0x7fc00000u, 0x7f800001u, 0xffc00000u,
    0x3f800000u, 0x3f801000u, 0x3f801001u, 0x3f803000u, 0x33000000u,
    0x33000001u, 0x33800000u, 0x33c00000u, 0x34200000u, 0x387fc000u,
    0x387fdfffu, 0x387fe000u, 0x38800000u, 0x477fe000u, 0x477fefffu,
    0x477ff000u, 0x00000001u};
  for (unsigned i = 0; i < 1000000; ++i) {
    uint32_t bits = i < edges.size() ? edges[i] : rng();
    check(vortex::CmuEpilogue::relu_half(bits) == reference(bits), "native conversion reference");
    ++numerical;
  }
  std::vector<uint32_t> boundaries(edges.begin(), edges.end());
  for (uint16_t lower = 0; lower < 0x7bff; ++lower) {
    uint16_t upper = lower + 1;
    _Float16 lo, hi;
    std::memcpy(&lo, &lower, 2);
    std::memcpy(&hi, &upper, 2);
    float midpoint = (float(lo) + float(hi)) * 0.5f;
    uint32_t bits;
    std::memcpy(&bits, &midpoint, 4);
    for (int delta : {-1, 0, 1}) {
      boundaries.push_back(bits + delta);
      boundaries.push_back((bits + delta) | 0x80000000u);
    }
  }
  unsigned boundary_index = 0;
  std::vector<unsigned> shapes = {1, 2, 16, 17, 127, 128};
  shapes.insert(shapes.end(), (boundaries.size() + 16383) / 16384, 128);
  std::array<std::array<uint32_t,16>,512> ram{};
  std::array<uint32_t,16> read_data{};
  for (unsigned m : shapes) {
    for (unsigned slot = 0; slot < 2; ++slot) {
      const unsigned base = std::min(7u, 512u - m*4);
      for (auto& row : ram) {
        for (auto& value : row) {
          value = rng() % 3 ? uint32_t(rng()) : edges[rng() % edges.size()];
        }
      }
      for (unsigned row = base; row < base + m*4; ++row) {
        for (auto& value : ram[row]) {
          if (boundary_index < boundaries.size()) {
            value = boundaries[boundary_index++];
          }
        }
      }
      unsigned operands = 0, memories = 0;
      bool sent = false, finished = false;
      for (unsigned cycle = 0; cycle < 100000 && !finished; ++cycle) {
        bool reset = cycle < 2;
        vortex::CmuEpilogue::Inputs in;
        in.command_valid = !reset && !sent;
        in.slot = slot; in.m = m; in.acc = base;
        in.dst = 0x10000 + (VX_CFG_MEM_ADDR_WIDTH > 32 ? (uint64_t(1) << 35) : 0);
        in.stride = 192; in.tag = 42;
        in.acc_ready = rng() % 4 != 0;
        in.operand_ready = rng() % 4 != 0;
        in.mem_ready = rng() % 4 != 0;
        in.done_ready = rng() % 4 != 0;
        in.acc_data = read_data;
        rtl.clk = 0; rtl.reset = reset;
        rtl.cmd_valid = in.command_valid; rtl.cmd_slot = slot;
        rtl.cmd_m = m; rtl.cmd_acc = base; rtl.cmd_dst = in.dst;
        rtl.cmd_stride = in.stride; rtl.cmd_tag = in.tag;
        rtl.done_ready = in.done_ready; rtl.acc_ready = in.acc_ready;
        rtl.operand_ready = in.operand_ready; rtl.mem_ready = in.mem_ready;
        for (unsigned i = 0; i < 16; ++i) {
          rtl.acc_data[i] = read_data[i];
        }
        rtl.eval();
        auto out = model.outputs();
        if (!reset) {
          check(bool(rtl.cmd_ready) == out.command_ready && bool(rtl.busy) == out.busy, "command parity");
          check(bool(rtl.done_valid) == out.done_valid && rtl.done_tag == out.tag, "completion parity");
          check(bool(rtl.acc_valid) == out.acc_valid && rtl.acc_row == out.acc_row, "read parity");
          check(bool(rtl.operand_valid) == out.operand_valid && rtl.operand_addr == out.operand_addr, "operand parity");
          check(bool(rtl.operand_last) == out.operand_last, "last beat parity");
          check(bool(rtl.mem_valid) == out.mem_valid && rtl.mem_addr == out.mem_addr, "memory parity");
          for (unsigned i = 0; i < 8; ++i) {
            check(rtl.operand_data[i] == out.operand_data[i], "operand data parity");
          }
          for (unsigned i = 0; i < 16; ++i) {
            check(rtl.mem_data[i] == out.mem_data[i], "memory data parity");
          }
          if (rtl.cmd_ready && in.command_valid) {
            sent = true;
          }
          if (rtl.operand_valid && in.operand_ready) {
            check(rtl.operand_addr == slot * 1024 + operands, "operand layout");
            check(bool(rtl.operand_last) == (operands == m*4-1), "operand completion");
            for (unsigned i = 0; i < 16; ++i) {
              uint16_t actual = rtl.operand_data[i/2] >> ((i%2)*16);
              if (actual != reference(ram[base+operands][i])) {
                std::fprintf(stderr, "M=%u slot=%u base=%u beat=%u lane=%u input=%08x actual=%04x expected=%04x\n",
                    m, slot, base, operands, i, ram[base+operands][i], actual, reference(ram[base+operands][i]));
              }
              check(actual == reference(ram[base+operands][i]), "RTL conversion reference");
              ++numerical;
            }
            ++operands;
          }
          if (rtl.mem_valid && in.mem_ready) {
            check(rtl.mem_addr == (in.dst >> 6) + (memories/2)*3 + memories%2, "validation output stride");
            for (unsigned i = 0; i < 32; ++i) {
              uint16_t actual = rtl.mem_data[i/2] >> ((i%2)*16);
              check(actual == reference(ram[base+memories*2+i/16][i%16]), "validation output value");
            }
            ++memories;
          }
          if (rtl.acc_valid && in.acc_ready) {
            read_data = ram[rtl.acc_row];
          }
          if (rtl.done_valid && in.done_ready) {
            check(operands == m*4 && memories == m*2, "all outputs precede completion");
            finished = true;
          }
        }
        model.tick(in, reset);
        rtl.clk = 1; rtl.eval();
        ++cycles;
      }
      check(finished, "epilogue timeout");
    }
  }
  check(boundary_index == boundaries.size(), "all FP16 rounding boundaries exercised in RTL");
  std::printf("PASS: epilogue native checks=%u RTL/model cycles=%u\n", numerical, cycles);
}
