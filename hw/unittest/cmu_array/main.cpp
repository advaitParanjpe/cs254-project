// CMU systolic array test.
//
// Drives random blocks through VX_cmu_array and the CmuArray model: random
// M (1..128), back-to-back flips at the minimum spacing max(M, DIM) as well
// as random gaps, each block's B rows presented in the DIM cycles before its
// flip, and random junk on w_data at every other cycle (it must never reach a
// result). Checks, every cycle, that RTL and model agree on every output, and
// for every valid output row that
//   - it appears exactly latency() cycles after its A row, with its metadata,
//   - out[c] equals the column chain fma(A[DIM-1], W[DIM-1][c], ...
//     fma(A[0], W[0][c], +0)) for the weights of the block it belongs to.

#include "VVX_cmu_array.h"
#include "cmu_array.h"
#include <verilated.h>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vortex;

namespace {

constexpr uint32_t DIM = 16;

std::string hex(uint32_t v) {
  char buf[16];
  snprintf(buf, sizeof(buf), "0x%08x", v);
  return buf;
}

// Mostly ordinary fp16 values, so sums stay meaningful, with some specials.
class Gen {
public:
  explicit Gen(uint32_t seed) : rng_(seed) {}
  uint16_t fp16() {
    uint32_t k = rng_() % 64;
    if (k == 0) {
      static const uint16_t sp[] = {0x0000, 0x8000, 0x7c00, 0xfc00, 0x7e00, 0x0001, 0x8400, 0x7bff};
      return sp[rng_() % 8];
    }
    uint16_t sign = (rng_() & 1) << 15;
    uint16_t exp  = 9 + rng_() % 12;        // about 2^-6 .. 2^5
    return sign | (exp << 10) | (rng_() & 0x3ff);
  }
  uint32_t below(uint32_t n) { return rng_() % n; }
  bool chance(uint32_t one_in) { return rng_() % one_in == 0; }
private:
  std::mt19937 rng_;
};

struct Block {
  uint32_t T = 0;                          // cycle of the first A row (flip)
  uint32_t m = 0;
  std::vector<std::vector<uint16_t>> w;    // [DIM rows][DIM cols]
  std::vector<std::vector<uint16_t>> a;    // [m][DIM]
};

class Testbench {
public:
  Testbench() : model_(DIM, 1) {}

  void require(bool cond, const std::string& msg) const {
    if (!cond) {
      throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + msg);
    }
  }

  void step(const CmuArray::Inputs& in, bool rst = false) {
    dut_.clk = 0;
    dut_.reset = rst;
    dut_.a_valid = in.a_valid;
    dut_.flip = in.flip;
    dut_.meta_in = static_cast<uint32_t>(in.meta);
    for (uint32_t i = 0; i < DIM; ++i) {
      set16(dut_.a_data, i, in.a[i]);
      set16(dut_.w_data, i, in.w[i]);
    }
    dut_.eval();
    dut_.clk = 1;
    dut_.eval();
    model_.tick(in, rst);
    ++cycle_;

    auto want = model_.outputs();
    require(bool(dut_.out_valid) == want.valid, "out_valid parity");
    if (want.valid) {
      require(dut_.meta_out == static_cast<uint32_t>(want.meta), "meta parity");
      for (uint32_t c = 0; c < DIM; ++c) {
        uint32_t got = dut_.out_data[c];
        require(got == want.data[c], "out_data[" + std::to_string(c) + "] parity: rtl " +
                                     hex(got) + " model " + hex(want.data[c]));
      }
    }
  }

  CmuArray::Outputs out() const { return model_.outputs(); }
  uint64_t cycle() const { return cycle_; }
  uint32_t latency() const { return model_.latency(); }

private:
  static void set16(VlWide<8>& w, uint32_t i, uint16_t v) {
    uint32_t word = i / 2, sh = (i % 2) * 16;
    w[word] = (w[word] & ~(0xffffu << sh)) | (uint32_t(v) << sh);
  }

  VVX_cmu_array dut_;
  CmuArray model_;
  uint64_t cycle_ = 0;
};

// One run: a reset, then `nblocks` random blocks; returns rows checked.
uint64_t run(Testbench& tb, uint32_t seed, uint32_t nblocks, bool min_spacing) {
  Gen gen(seed);
  std::vector<Block> blocks(nblocks);
  uint32_t t = DIM + 2 + gen.below(4);     // room for the first preload
  for (auto& b : blocks) {
    b.T = t;
    b.m = gen.chance(4) ? 1 + gen.below(DIM) : 1 + gen.below(128);
    b.w.assign(DIM, std::vector<uint16_t>(DIM));
    for (auto& row : b.w) for (auto& x : row) x = gen.fp16();
    b.a.assign(b.m, std::vector<uint16_t>(DIM));
    for (auto& row : b.a) for (auto& x : row) x = gen.fp16();
    t += std::max(b.m, DIM) + (min_spacing ? 0 : gen.below(6));
  }
  const uint32_t end = t + tb.latency() + 4;

  // Expected output rows by id: (block, row) -> column sums.
  std::map<uint64_t, std::vector<uint32_t>> expect;
  std::map<uint64_t, uint64_t> due;
  for (uint32_t j = 0; j < nblocks; ++j) {
    for (uint32_t m = 0; m < blocks[j].m; ++m) {
      std::vector<uint32_t> col(DIM);
      for (uint32_t c = 0; c < DIM; ++c) {
        uint32_t s = 0;   // +0
        for (uint32_t r = 0; r < DIM; ++r) {
          s = cmu_mac(blocks[j].a[m][r], blocks[j].w[r][c], s);
        }
        col[c] = s;
      }
      uint64_t id = (uint64_t(j) << 8) | m;
      expect[id] = col;
    }
  }

  CmuArray::Inputs idle;
  idle.a.assign(DIM, 0);
  idle.w.assign(DIM, 0);
  tb.step(idle, true);
  const uint64_t t0 = tb.cycle();    // logical cycle 0 is the step after reset

  uint64_t checked = 0;
  for (uint32_t c = 0; c < end; ++c) {
    CmuArray::Inputs in;
    in.a.assign(DIM, 0);
    in.w.resize(DIM);
    for (auto& x : in.w) x = gen.fp16();          // junk unless a preload row
    for (uint32_t j = 0; j < nblocks; ++j) {
      const auto& b = blocks[j];
      if (c == b.T) {
        in.flip = true;
      }
      if (c >= b.T && c < b.T + b.m) {
        uint32_t m = c - b.T;
        in.a_valid = true;
        in.a = b.a[m];
        in.meta = (uint64_t(j) << 8) | m;
        due[in.meta] = tb.cycle() + tb.latency();
      }
      if (b.T >= 1 + c && b.T - 1 - c < DIM) {      // B row r = T-1-c
        in.w = b.w[b.T - 1 - c];
      }
    }
    tb.step(in);

    auto o = tb.out();
    if (o.valid) {
      auto it = expect.find(o.meta);
      tb.require(it != expect.end(), "unexpected output row " + std::to_string(o.meta));
      tb.require(due[o.meta] == tb.cycle(),
                 "row " + std::to_string(o.meta) + " arrived at " + std::to_string(tb.cycle() - t0) +
                 ", expected " + std::to_string(due[o.meta] - t0));
      for (uint32_t col = 0; col < DIM; ++col) {
        tb.require(o.data[col] == it->second[col],
                   "row " + std::to_string(o.meta) + " col " + std::to_string(col) + ": got " +
                   hex(o.data[col]) + ", reference " + hex(it->second[col]));
      }
      expect.erase(it);
      ++checked;
    }
  }
  tb.require(expect.empty(), std::to_string(expect.size()) + " rows never came out");
  return checked;
}

} // namespace

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    Testbench tb;
    uint64_t rows = 0;
    rows += run(tb, 1, 40, true);
    rows += run(tb, 2, 40, false);
    for (uint32_t seed : {254u, 0xc0ffeeu, 7u}) {
      rows += run(tb, seed, 60, seed & 1);
    }
    std::cout << "PASS: CMU array, " << rows << " rows checked against the reference, "
              << tb.cycle() << " cycles RTL = model, latency " << tb.latency() << "\n";
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
