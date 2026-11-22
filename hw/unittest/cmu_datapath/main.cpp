// CMU datapath test: operand SRAM + block executor + systolic array +
// accumulator SRAM (VX_cmu_datapath against the CmuDatapath model).
//
// Each COMPUTE command is issued the way VX_cmu_sequencer expands it: 16 block
// ops, K chunks outer and N chunks inner, with the slot layout of
// cmu_sequencer.md (A of slot s in bank 2s, B in bank 2s+1). Operands are
// written through the SRAM write port while the other slot computes. Commands
// either overwrite their accumulator rows or add to them (a K = 128 GEMM as two
// commands). Every cycle the RTL must match the model; at the end the
// accumulator must match an independent reference (Gemmini WS rounding: a
// fused multiply-add chain down each 16-deep column, then an fp32 add into the
// stored row), and every block's done tag must have arrived exactly once, in
// order, after its acceptance.

#include "VVX_cmu_datapath.h"
#include "cmu_datapath.h"
#include <rvfloats.h>
#include <verilated.h>
#include <cstring>
#include <deque>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vortex;

namespace {

constexpr uint32_t DIM = 16, TILE_M = 128, TILE_N = 64, TILE_K = 64;
constexpr uint32_t KC = TILE_K / DIM, NC = TILE_N / DIM;     // 4 x 4 blocks
constexpr uint32_t BANK_ROWS = 512, ACC_ROWS = 512;

std::string hex(uint32_t v) {
  char buf[16];
  snprintf(buf, sizeof(buf), "0x%08x", v);
  return buf;
}

class Gen {
public:
  explicit Gen(uint32_t seed) : rng_(seed) {}
  uint16_t fp16() {
    uint32_t k = rng_() % 128;
    if (k == 0) {
      static const uint16_t sp[] = {0x0000, 0x8000, 0x7c00, 0xfc00, 0x7e00, 0x0001, 0x8400, 0x7bff};
      return sp[rng_() % 8];
    }
    uint16_t sign = (rng_() & 1) << 15;
    uint16_t exp  = 9 + rng_() % 12;
    return sign | (exp << 10) | (rng_() & 0x3ff);
  }
  uint32_t below(uint32_t n) { return rng_() % n; }
  bool chance(uint32_t one_in) { return rng_() % one_in == 0; }
private:
  std::mt19937 rng_;
};

// One stage of operands in a slot: A[m][k] (TILE_M x TILE_K), B[k][n] (TILE_K x TILE_N).
struct Stage {
  std::vector<std::vector<uint16_t>> a, b;
};

class Testbench {
public:
  Testbench() {}

  void require(bool cond, const std::string& msg) const {
    if (!cond) {
      throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + msg);
    }
  }

  // One edge; returns the pre-edge outputs (checked RTL = model).
  CmuDatapath::Outputs step(const CmuDatapath::Inputs& in, bool rst = false) {
    dut_.clk = 0;
    dut_.reset = rst;
    dut_.wr_valid = in.wr_valid;
    dut_.wr_addr = in.wr_addr;
    for (uint32_t w = 0; w < DIM / 2; ++w) {
      uint32_t v;
      std::memcpy(&v, &in.wr_data[4 * w], 4);
      dut_.wr_data[w] = v;
    }
    dut_.wr_byteen = static_cast<uint32_t>(in.wr_byteen);
    dut_.block_valid = in.block_valid;
    dut_.block_a_addr = in.block.a_addr;
    dut_.block_a_stride = in.block.a_stride;
    dut_.block_b_addr = in.block.b_addr;
    dut_.block_b_stride = in.block.b_stride;
    dut_.block_acc_addr = in.block.acc_addr;
    dut_.block_acc_stride = in.block.acc_stride;
    dut_.block_m = in.block.m;
    dut_.block_accumulate = in.block.accumulate;
    dut_.block_tag = in.block.tag;
    dut_.acc_rd_valid = in.acc_rd_valid;
    dut_.acc_rd_row = in.acc_rd_row;
    dut_.eval();

    auto want = model_.outputs(in);
    require(bool(dut_.wr_ready) == want.wr_ready, "wr_ready parity");
    require(bool(dut_.block_ready) == want.block_ready, "block_ready parity");
    require(bool(dut_.block_done_valid) == want.block_done_valid, "block_done_valid parity");
    if (want.block_done_valid) {
      require(dut_.block_done_tag == want.block_done_tag, "block_done_tag parity");
    }
    require(bool(dut_.acc_rd_ready) == want.acc_rd_ready, "acc_rd_ready parity");
    require(bool(dut_.protocol_error) == want.protocol_error, "protocol_error parity");
    for (uint32_t i = 0; i < DIM; ++i) {
      require(dut_.acc_rd_data[i] == want.acc_rd_data[i],
              "acc_rd_data[" + std::to_string(i) + "] parity: rtl " + hex(dut_.acc_rd_data[i]) +
              " model " + hex(want.acc_rd_data[i]));
    }

    dut_.clk = 1;
    dut_.eval();
    model_.tick(in, rst);
    ++cycle_;
    return want;
  }

  uint64_t cycle() const { return cycle_; }

private:
  VVX_cmu_datapath dut_;
  CmuDatapath model_;
  uint64_t cycle_ = 0;
};

CmuDatapath::Inputs idle_inputs() {
  CmuDatapath::Inputs in;
  in.wr_data.assign(DIM * 2, 0);
  return in;
}

// A write job: rows of one slot still to be written (address, bytes, byte enable).
struct RowWrite {
  uint32_t addr;
  std::vector<uint8_t> bytes;
  uint32_t byteen;
};
struct WriteJob {
  std::deque<RowWrite> rows;
};

// Paths the stimulus must have exercised.
struct Coverage {
  uint64_t wr_stalls = 0, rd_stalls = 0, partial_writes = 0, rewrites = 0;
};
Coverage g_cov;

void queue_stage(WriteJob& job, uint32_t slot, const Stage& st, Gen& gen) {
  std::vector<std::pair<uint32_t, std::vector<uint8_t>>> rows;
  for (uint32_t m = 0; m < TILE_M; ++m) {
    for (uint32_t kb = 0; kb < KC; ++kb) {
      std::vector<uint8_t> bytes(DIM * 2);
      std::memcpy(bytes.data(), &st.a[m][kb * DIM], DIM * 2);
      rows.emplace_back(2 * slot * BANK_ROWS + m * KC + kb, bytes);
    }
  }
  for (uint32_t k = 0; k < TILE_K; ++k) {
    for (uint32_t nb = 0; nb < NC; ++nb) {
      std::vector<uint8_t> bytes(DIM * 2);
      std::memcpy(bytes.data(), &st.b[k][nb * DIM], DIM * 2);
      rows.emplace_back((2 * slot + 1) * BANK_ROWS + k * NC + nb, bytes);
    }
  }
  // Some rows arrive as two writes with complementary byte enables.
  std::vector<RowWrite> writes;
  for (auto& r : rows) {
    if (gen.chance(4)) {
      uint32_t mask;
      do { mask = gen.below(0xffffffffu); } while (mask == 0 || mask == 0xffffffffu);
      writes.push_back({r.first, r.second, mask});
      writes.push_back({r.first, r.second, ~mask});
    } else {
      writes.push_back({r.first, r.second, 0xffffffffu});
    }
  }
  // in random order, as DXA may deliver them
  for (size_t i = writes.size(); i > 1; --i) {
    std::swap(writes[i - 1], writes[gen.below(i)]);
  }
  for (auto& w : writes) job.rows.push_back(w);
}

void drive_write(CmuDatapath::Inputs& in, const RowWrite& w) {
  in.wr_valid = true;
  in.wr_addr = w.addr;
  in.wr_data = w.bytes;
  in.wr_byteen = w.byteen;
  if (w.byteen != 0xffffffffu) ++g_cov.partial_writes;
}

// A random row of a slot's A or B with the data it holds.
RowWrite slot_row(uint32_t slot, const Stage& st, Gen& gen) {
  std::vector<uint8_t> bytes(DIM * 2);
  if (gen.chance(2)) {
    uint32_t m = gen.below(TILE_M), kb = gen.below(KC);
    std::memcpy(bytes.data(), &st.a[m][kb * DIM], DIM * 2);
    return {2 * slot * BANK_ROWS + m * KC + kb, bytes, 0xffffffffu};
  }
  uint32_t k = gen.below(TILE_K), nb = gen.below(NC);
  std::memcpy(bytes.data(), &st.b[k][nb * DIM], DIM * 2);
  return {(2 * slot + 1) * BANK_ROWS + k * NC + nb, bytes, 0xffffffffu};
}

struct Command {
  uint32_t slot, m, acc_base;
  bool accumulate;
};

// Cycles from a block op's acceptance to its done pulse, minus m (the same for
// every op: nothing in the pipeline stalls). Set by the first op, checked after.
int64_t g_done_latency = -1;

void run(uint32_t seed, uint32_t ncmds, uint64_t& checked_rows, uint64_t& blocks_done, uint64_t& cycles) {
  Gen gen(seed);
  Testbench tb;
  tb.step(idle_inputs(), true);

  // Reference accumulator, updated per command in block order.
  std::vector<std::vector<uint32_t>> ref(ACC_ROWS, std::vector<uint32_t>(DIM, 0));
  std::vector<bool> ref_written(ACC_ROWS, false);

  auto new_stage = [&]() {
    Stage st;
    st.a.assign(TILE_M, std::vector<uint16_t>(TILE_K));
    st.b.assign(TILE_K, std::vector<uint16_t>(TILE_N));
    for (auto& r : st.a) for (auto& x : r) x = gen.fp16();
    for (auto& r : st.b) for (auto& x : r) x = gen.fp16();
    return st;
  };

  // Load slot 0 first (nothing computes yet).
  Stage slots[2] = {new_stage(), new_stage()};
  WriteJob job;
  queue_stage(job, 0, slots[0], gen);
  while (!job.rows.empty()) {
    auto in = idle_inputs();
    drive_write(in, job.rows.front());
    auto o = tb.step(in);
    if (o.wr_ready) job.rows.pop_front();
  }

  struct Pending { uint32_t tag, m; uint64_t accepted; };
  std::deque<Pending> expected_done;
  std::deque<RowWrite> rewrite;   // to the slot under compute
  uint32_t acc_base = 0, cur_m = 0;
  for (uint32_t ci = 0; ci < ncmds; ++ci) {
    uint32_t slot = ci % 2;
    Command cmd;
    cmd.slot = slot;
    // An accumulating command continues the previous one's C tile (a GEMM with
    // K > TILE_K), so it has the same M and rows.
    cmd.accumulate = (ci > 0) && gen.chance(2);
    if (!cmd.accumulate) {
      cur_m = gen.chance(3) ? 1 + gen.below(DIM) : 1 + gen.below(TILE_M);
      acc_base = gen.below(ACC_ROWS / (TILE_M * NC)) * TILE_M * NC;
    }
    cmd.m = cur_m;
    cmd.acc_base = acc_base;

    // Load the other slot while this command computes.
    slots[1 - slot] = new_stage();
    queue_stage(job, 1 - slot, slots[1 - slot], gen);

    // Reference for this command.
    const Stage& st = slots[slot];
    for (uint32_t kb = 0; kb < KC; ++kb) {
      for (uint32_t nb = 0; nb < NC; ++nb) {
        bool acc = cmd.accumulate || kb != 0;
        for (uint32_t m = 0; m < cmd.m; ++m) {
          uint32_t row = cmd.acc_base + m * NC + nb;
          for (uint32_t c = 0; c < DIM; ++c) {
            uint32_t s = 0;
            for (uint32_t r = 0; r < DIM; ++r) {
              s = cmu_mac(st.a[m][kb * DIM + r], st.b[kb * DIM + r][nb * DIM + c], s);
            }
            ref[row][c] = acc ? rv_fadd_s(ref[row][c], s, 0, nullptr) : s;
          }
          ref_written[row] = true;
        }
      }
    }

    // Issue the 16 block ops, with random gaps; write the other slot meanwhile.
    uint32_t bi = 0;
    while (bi < KC * NC || !expected_done.empty() || !rewrite.empty()) {
      auto in = idle_inputs();
      if (bi < KC * NC && !gen.chance(4)) {
        uint32_t kb = bi / NC, nb = bi % NC;
        in.block_valid = true;
        in.block.a_addr = 2 * slot * BANK_ROWS + kb;
        in.block.a_stride = KC;
        in.block.b_addr = (2 * slot + 1) * BANK_ROWS + kb * DIM * NC + nb;
        in.block.b_stride = NC;
        in.block.acc_addr = cmd.acc_base + nb;
        in.block.acc_stride = NC;
        in.block.m = cmd.m;
        in.block.accumulate = cmd.accumulate || kb != 0;
        in.block.tag = (ci << 8) | bi;
      }
      // Now and then rewrite a row of the slot under compute with the data it
      // already holds: the write meets the array's reads in that bank and
      // must wait (wr_ready low) without disturbing the result.
      if (rewrite.empty() && gen.chance(40)) {
        rewrite.push_back(slot_row(slot, slots[slot], gen));
        ++g_cov.rewrites;
      }
      if (!rewrite.empty()) {
        drive_write(in, rewrite.front());
      } else if (!job.rows.empty() && !gen.chance(3)) {
        drive_write(in, job.rows.front());
      }
      // The C writer reading the accumulator meanwhile (data checked RTL = model).
      if (gen.chance(5)) {
        in.acc_rd_valid = true;
        in.acc_rd_row = gen.below(ACC_ROWS);
      }
      auto o = tb.step(in);
      if (in.acc_rd_valid && !o.acc_rd_ready) ++g_cov.rd_stalls;
      if (in.wr_valid && !o.wr_ready) ++g_cov.wr_stalls;
      if (in.wr_valid && o.wr_ready) {
        if (!rewrite.empty()) rewrite.pop_front(); else job.rows.pop_front();
      }
      const uint64_t now = tb.cycle() - 1;
      if (in.block_valid && o.block_ready) {
        expected_done.push_back({in.block.tag, in.block.m, now});
        ++bi;
      }
      if (o.block_done_valid) {
        tb.require(!expected_done.empty() && expected_done.front().tag == o.block_done_tag,
                   "done tag " + hex(o.block_done_tag) + " out of order or unexpected");
        const auto& p = expected_done.front();
        int64_t lat = int64_t(now - p.accepted) - int64_t(p.m);
        if (g_done_latency < 0) g_done_latency = lat;
        tb.require(lat == g_done_latency, "done " + std::to_string(lat) + " + m cycles after acceptance, expected " +
                   std::to_string(g_done_latency) + " + m");
        expected_done.pop_front();
        ++blocks_done;
      }
      tb.require(!o.protocol_error, "protocol_error raised");
      tb.require(tb.cycle() < 50'000'000, "timeout");
    }
    // Finish the other slot's writes before it is used.
    while (!job.rows.empty()) {
      auto in = idle_inputs();
      drive_write(in, job.rows.front());
      auto o = tb.step(in);
      if (o.wr_ready) job.rows.pop_front();
    }
  }

  // Read the whole accumulator back and compare written rows with the reference.
  for (uint32_t row = 0; row < ACC_ROWS; ++row) {
    auto in = idle_inputs();
    in.acc_rd_valid = true;
    in.acc_rd_row = row;
    auto o = tb.step(in);
    tb.require(o.acc_rd_ready, "acc read refused while idle");
    auto o2 = tb.step(idle_inputs());     // data the cycle after
    if (ref_written[row]) {
      for (uint32_t c = 0; c < DIM; ++c) {
        tb.require(o2.acc_rd_data[c] == ref[row][c],
                   "acc row " + std::to_string(row) + " col " + std::to_string(c) + ": got " +
                   hex(o2.acc_rd_data[c]) + ", reference " + hex(ref[row][c]));
      }
      ++checked_rows;
    }
  }
  cycles += tb.cycle();
}

} // namespace

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    uint64_t rows = 0, blocks = 0, cycles = 0;
    for (uint32_t seed : {1u, 254u, 0xc0ffeeu}) {
      run(seed, 8, rows, blocks, cycles);
    }
    std::cout << "PASS: CMU datapath, " << blocks << " block ops, " << rows
              << " accumulator rows equal the reference, " << cycles << " cycles RTL = model, done "
              << g_done_latency << " + m cycles after acceptance\n"
              << "  covered: " << g_cov.wr_stalls << " write stalls (" << g_cov.rewrites
              << " rewrites under compute), " << g_cov.partial_writes << " partial writes, "
              << g_cov.rd_stalls << " accumulator read stalls\n";
    if (g_cov.wr_stalls == 0 || g_cov.partial_writes == 0 || g_cov.rd_stalls == 0) {
      std::cerr << "FAIL: a stimulus path was not exercised\n";
      return 1;
    }
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
