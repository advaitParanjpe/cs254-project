// CMU processing element test.
//
// 1. cmu_mac() (softfloat) against an independent reference (exact fp16
//    decode + C fmaf), over every fp16 activation x special weights x special
//    partial sums, then random triples biased toward cancellation.
// 2. VX_cmu_pe (HardFloat RTL) against cmu_mac() and the CmuPe model, cycle by
//    cycle: an arithmetic sweep that gives every cycle its own weight, then
//    random valid / propagate / reset streams.
// 3. Directed timing checks of the Gemmini WS cell, written from the spec
//    rather than from the model.

#include "VVX_cmu_pe.h"
#include "cmu_pe.h"
#include <verilated.h>
#include <cmath>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vortex;

namespace {

constexpr uint32_t CANONICAL_NAN = 0x7fc00000;

std::string hex(uint32_t v) {
  char buf[16];
  snprintf(buf, sizeof(buf), "0x%08x", v);
  return buf;
}

// ---------------------------------------------------------------------------
// Independent reference

float h2f(uint16_t h) {
  int sign = h >> 15, exp = (h >> 10) & 0x1f, man = h & 0x3ff;
  float v;
  if (exp == 0) {
    v = std::ldexp(float(man), -24);
  } else if (exp == 31) {
    v = man ? NAN : INFINITY;
  } else {
    v = std::ldexp(float(man | 0x400), exp - 25);
  }
  return sign ? -v : v;
}

uint32_t f2u(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
float u2f(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }

uint32_t ref_mac(uint16_t a, uint16_t w, uint32_t c) {
  float r = std::fma(h2f(a), h2f(w), u2f(c));
  return std::isnan(r) ? CANONICAL_NAN : f2u(r);
}

// ---------------------------------------------------------------------------
// Operand sets

const std::vector<uint16_t> FP16_SPECIALS = {
  0x0000, 0x8000,                 // +-0
  0x0001, 0x8001, 0x03ff, 0x83ff, // smallest / largest subnormal
  0x0400, 0x8400,                 // smallest normal
  0x3c00, 0xbc00, 0x3c01, 0x3bff, // 1, -1, 1+ulp, 1-ulp
  0x3555, 0x4248, 0xc248,         // 1/3, pi, -pi
  0x7bff, 0xfbff,                 // largest normal
  0x7c00, 0xfc00,                 // +-inf
  0x7e00, 0x7d00, 0xfe01,         // quiet NaN, signaling NaN, negative NaN
  0x1400, 0x6800, 0x0200,         // 2^-10, 2^11, 2^-15
};

const std::vector<uint32_t> FP32_SPECIALS = {
  0x00000000, 0x80000000,         // +-0
  0x00000001, 0x80000001,         // smallest subnormal
  0x007fffff, 0x00800000,         // largest subnormal, smallest normal
  0x3f800000, 0xbf800000,         // +-1
  0x3f800001, 0x33800000,         // 1+ulp, 2^-24
  0x7f7fffff, 0xff7fffff,         // +-max
  0x7f800000, 0xff800000,         // +-inf
  0x7fc00000, 0x7fa00000,         // quiet NaN, signaling NaN
  0x4b800000, 0xcb7fffff,         // 2^24, -(2^24 - 1)
  0x2f800000, 0x0c000000,         // 2^-32, 2^-103 (normal, tiny)
};

class OperandGen {
public:
  explicit OperandGen(uint32_t seed) : rng_(seed) {}

  uint16_t fp16() {
    switch (rng_() % 4) {
    case 0:  return FP16_SPECIALS[rng_() % FP16_SPECIALS.size()];
    case 1:  return uint16_t(rng_() & 0x83ff);                 // subnormal or zero
    default: return uint16_t(rng_());
    }
  }

  // A partial sum for a * w: special, random, or near -(a * w) to force
  // cancellation and subnormal results.
  uint32_t fp32_for(uint16_t a, uint16_t w) {
    switch (rng_() % 6) {
    case 0: return FP32_SPECIALS[rng_() % FP32_SPECIALS.size()];
    case 1: return uint32_t(rng_());
    case 2: return uint32_t(rng_()) & 0x807fffff;                 // subnormal
    default: {
      float p = h2f(a) * h2f(w);                                  // exact
      if (!std::isfinite(p)) {
        return uint32_t(rng_());
      }
      int32_t delta = int32_t(rng_() % 9) - 4;
      return f2u(-p) + uint32_t(delta);
    }
    }
  }

  uint32_t bits() { return uint32_t(rng_()); }
  bool chance(uint32_t one_in) { return rng_() % one_in == 0; }

private:
  std::mt19937 rng_;
};

// ---------------------------------------------------------------------------
// 1. Model arithmetic against the independent reference

uint64_t check_model_arith() {
  uint64_t checked = 0;
  auto check = [&](uint16_t a, uint16_t w, uint32_t c) {
    uint32_t got = cmu_mac(a, w, c), want = ref_mac(a, w, c);
    if (got != want) {
      throw std::runtime_error("cmu_mac(" + hex(a) + ", " + hex(w) + ", " + hex(c) + ") = " +
                               hex(got) + ", reference " + hex(want));
    }
    ++checked;
  };
  for (uint32_t a = 0; a < 0x10000; ++a) {
    for (uint16_t w : FP16_SPECIALS) {
      for (uint32_t c : FP32_SPECIALS) {
        check(uint16_t(a), w, c);
      }
    }
  }
  OperandGen gen(17);
  for (int i = 0; i < 20000000; ++i) {
    uint16_t a = gen.fp16(), w = gen.fp16();
    check(a, w, gen.fp32_for(a, w));
  }
  return checked;
}

// ---------------------------------------------------------------------------
// RTL harness

class Testbench {
public:
  Testbench() { reset(); }

  void require(bool cond, const std::string& msg) const {
    if (!cond) {
      throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + msg);
    }
  }

  void reset() {
    step({}, true);
  }

  // One rising edge with these inputs; then compare RTL and model outputs.
  void step(const CmuPe::Inputs& in, bool rst = false) {
    dut_.clk = 0;
    dut_.reset = rst;
    dut_.in_valid = in.valid;
    dut_.in_a = in.a;
    dut_.in_b = in.b;
    dut_.in_d = in.d;
    dut_.in_prop = in.prop;
    dut_.eval();
    dut_.clk = 1;
    dut_.eval();
    model_.tick(in, rst);
    ++cycle_;
    auto want = model_.outputs();
    auto got = out();
    require(got.valid == want.valid, "out_valid parity");
    require(got.a == want.a, "out_a parity");
    require(got.d == want.d, "out_d parity: rtl " + hex(got.d) + " model " + hex(want.d));
    require(got.prop == want.prop, "out_prop parity");
    require(got.b == want.b, "out_b parity: rtl " + hex(got.b) + " model " + hex(want.b));
  }

  CmuPe::Outputs out() const {
    CmuPe::Outputs o;
    o.valid = dut_.out_valid;
    o.a = dut_.out_a;
    o.b = dut_.out_b;
    o.d = dut_.out_d;
    o.prop = dut_.out_prop;
    return o;
  }

  uint64_t cycles() const { return cycle_; }

private:
  VVX_cmu_pe dut_;
  CmuPe model_;
  uint64_t cycle_ = 0;
};

// ---------------------------------------------------------------------------
// 2a. Arithmetic through the RTL cell. With valid high and propagate toggling
// every cycle, the weight driven on in_d at cycle t-1 is the active weight
// after edge t, so out_b = mac(a_t, d_{t-1}, b_t) and every cycle tests a new
// (a, w, c) triple.

uint64_t rtl_arith(Testbench& tb) {
  uint64_t checked = 0;
  CmuPe::Inputs in;
  in.valid = true;
  uint16_t prev_d = 0;
  bool prop = false;
  auto issue = [&](uint16_t a, uint16_t w_next, uint32_t c) {
    in.a = a;
    in.b = c;
    in.d = w_next;
    in.prop = prop;
    uint16_t w = prev_d;
    tb.step(in);
    if (checked >= 2) {  // first two cycles load the weight registers
      uint32_t want = ref_mac(a, w, c);
      tb.require(tb.out().b == want, "out_b(" + hex(a) + ", " + hex(w) + ", " + hex(c) +
                                         ") = " + hex(tb.out().b) + ", reference " + hex(want));
    }
    prev_d = w_next;
    prop = !prop;
    ++checked;
  };

  OperandGen gen(254);
  // every fp16 activation against each special weight and a few partial sums
  const std::vector<uint32_t> cs = {0x00000000, 0x80000000, 0x3f800000, 0x7f800000,
                                    0x7fc00000, 0x00000001};
  for (uint16_t w : FP16_SPECIALS) {
    for (uint32_t c : cs) {
      for (uint32_t a = 0; a < 0x10000; ++a) {
        issue(uint16_t(a), w, c);
      }
    }
  }
  // random triples; the partial sum targets the weight that will be active
  for (int i = 0; i < 2000000; ++i) {
    uint16_t a = gen.fp16();
    uint16_t w_next = gen.fp16();
    issue(a, w_next, gen.fp32_for(a, prev_d));
  }
  return checked;
}

// 2b. Random control: valid, propagate and reset change at random; the RTL
// must track the model on every output every cycle.
void rtl_random(Testbench& tb, uint32_t seed, int cycles) {
  OperandGen gen(seed);
  CmuPe::Inputs in;
  for (int i = 0; i < cycles; ++i) {
    in.valid = !gen.chance(5);
    if (gen.chance(3)) {
      in.prop = !in.prop;
    }
    in.a = gen.fp16();
    in.d = gen.fp16();
    in.b = gen.fp32_for(in.a, in.d);
    tb.step(in, gen.chance(1000));
  }
}

// ---------------------------------------------------------------------------
// 3. Directed timing, from the Gemmini WS PE + mesh register spec

void directed(Testbench& tb) {
  const uint16_t W   = 0x4248;      // pi
  const uint16_t V   = 0xc000;      // -2
  const uint16_t ONE = 0x3c00;
  const uint16_t TWO = 0x4000;
  const uint32_t MINUS_TWO = 0xc0000000;
  const uint32_t MINUS_FOUR = 0xc0800000;

  tb.reset();
  tb.require(!tb.out().valid, "reset clears valid");

  // prop held at 0: d shifts through w2. A weight on in_d at edge t is on
  // out_d after edge t+1: one edge into the mesh register, one into w2.
  CmuPe::Inputs in;
  in.valid = true;
  in.prop = false;
  in.d = W;
  tb.step(in);                                   // d_r = W
  in.d = V;
  tb.step(in);                                   // w2 = W, d_r = V
  tb.require(tb.out().d == W, "weight reaches out_d two valid edges after in_d");
  tb.require(tb.out().valid && !tb.out().prop, "valid and prop pass through");

  // Flip prop. On the flip edge w2 still loads (it takes V, the weight that
  // was in flight), then becomes the active weight: the weight that ends up
  // active is the one on in_d the cycle before the flip.
  in.prop = true;
  in.a = ONE;
  in.b = 0;
  in.d = 0;
  tb.step(in);                                   // w2 = V, prop_r = 1
  tb.require(tb.out().prop, "prop reaches the cell one edge after in_prop");
  tb.require(tb.out().b == MINUS_TWO, "active weight = in_d from the cycle before the flip");
  tb.step(in);                                   // w1 = 0
  tb.require(tb.out().b == MINUS_TWO, "w2 stays active while prop = 1");
  tb.require(tb.out().d == 0, "w1 now loads and drives out_d");

  // valid low holds b, d, prop and both weights; a still moves every cycle
  uint16_t held_d = tb.out().d;
  bool held_prop = tb.out().prop;
  CmuPe::Inputs idle;
  idle.valid = false;
  idle.a = TWO;
  idle.b = 0x3f800000;
  idle.d = 0x7bff;
  idle.prop = !held_prop;
  for (int i = 0; i < 4; ++i) {
    tb.step(idle);
    tb.require(!tb.out().valid, "valid low passes through");
    tb.require(tb.out().a == TWO, "a moves while valid is low");
    tb.require(tb.out().d == held_d && tb.out().prop == held_prop, "valid low holds d and prop");
    tb.require(tb.out().b == MINUS_FOUR, "valid low holds b and the weights");
  }

  // reset clears valid only; weights and data registers survive
  tb.reset();
  tb.require(!tb.out().valid, "reset clears valid");
  idle.a = ONE;
  tb.step(idle);
  tb.require(tb.out().b == MINUS_TWO, "reset keeps weights and partial sum");
}

} // namespace

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    uint64_t model_checks = check_model_arith();
    std::cout << "PASS: cmu_mac vs fmaf reference, " << model_checks << " triples\n";

    Testbench tb;
    directed(tb);
    std::cout << "PASS: directed WS timing\n";

    uint64_t rtl_checks = rtl_arith(tb);
    std::cout << "PASS: RTL cell arithmetic, " << rtl_checks << " triples\n";

    for (uint32_t seed : {1u, 254u, 0xc0ffeeu}) {
      rtl_random(tb, seed, 1000000);
    }
    std::cout << "PASS: CMU PE, " << tb.cycles()
              << " cycles RTL = model (directed + arithmetic + 3 random seeds)\n";
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
