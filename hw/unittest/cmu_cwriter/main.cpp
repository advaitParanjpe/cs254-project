// CMU C writer test: VX_cmu_cwriter against the CmuCWriter model and against
// the store-op definition.
//
// A C++ accumulator answers the read port the cycle after each accepted read
// (like the SRAM's output register) and drops acc_rd_ready at random, as the
// array's accumulate reads do. A C++ memory accepts writes at random, with
// occasional long stalls. Store ops have random M, chunks, strides and
// addresses; the accumulator changes between ops. Checks every cycle: RTL =
// model on every output. Checks per op: exactly M x chunks line writes, in
// row-then-chunk order, each to dst_addr + i*dst_stride + 64*j with
// accumulator row acc_addr + i*acc_stride + j, full byte enable; done with the
// op's tag in the cycle the last write is accepted. Then: back-to-back
// throughput (one write per cycle, done N + 2 cycles after acceptance) and a
// malformed op (no writes, done, sticky protocol_error).

#include "VVX_cmu_cwriter_top.h"
#include "cmu_cwriter.h"
#include <verilated.h>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vortex;

namespace {

constexpr uint32_t DIM = 16, TILE_M = 128, N_CHUNKS = 4, ACC_ROWS = 512, LINE = 64;
constexpr uint32_t MEM_ADDR_W = 26;   // 32-bit byte address, 64-byte lines

std::string hex(uint64_t v) {
  char buf[24];
  snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)v);
  return buf;
}

class Gen {
public:
  explicit Gen(uint32_t seed) : rng_(seed) {}
  uint32_t u32() { return rng_(); }
  uint32_t below(uint32_t n) { return rng_() % n; }
  bool chance(uint32_t one_in) { return rng_() % one_in == 0; }
private:
  std::mt19937 rng_;
};

struct Write {
  uint64_t line;
  std::vector<uint32_t> data;
};

class Testbench {
public:
  Testbench() : model_(CmuCWriter::Config{DIM, TILE_M, N_CHUNKS, ACC_ROWS, 4, MEM_ADDR_W}) {
    acc_.assign(ACC_ROWS, std::vector<uint32_t>(DIM, 0));
    rd_reg_.assign(DIM, 0);
  }

  void require(bool cond, const std::string& msg) const {
    if (!cond) throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + msg);
  }

  std::vector<std::vector<uint32_t>>& acc() { return acc_; }

  // One edge. Returns the pre-edge outputs; records accepted writes.
  CmuCWriter::Outputs step(bool store_valid, const CmuCWriter::StoreOp& op, bool rd_ready,
                           bool mem_ready, bool rst = false) {
    dut_.clk = 0;
    dut_.reset = rst;
    dut_.store_valid = store_valid;
    dut_.store_acc_addr = op.acc_addr;
    dut_.store_acc_stride = op.acc_stride;
    dut_.store_m = op.m;
    dut_.store_n_chunks = op.n_chunks;
    dut_.store_dst_addr = op.dst_addr;
    dut_.store_dst_stride = op.dst_stride;
    dut_.store_tag = op.tag;
    dut_.acc_rd_ready = rd_ready;
    for (uint32_t i = 0; i < DIM; ++i) dut_.acc_rd_data[i] = rd_reg_[i];
    dut_.mem_req_ready = mem_ready;
    dut_.eval();

    CmuCWriter::Inputs in;
    in.store_valid = store_valid;
    in.store = op;
    in.acc_rd_ready = rd_ready;
    in.acc_rd_data = rd_reg_;
    in.mem_req_ready = mem_ready;
    auto want = model_.outputs(in);

    // State is undefined until the first reset edge; compare outside reset.
    if (!rst) check(want);

    // environment: accumulator output register, memory
    if (!rst && want.acc_rd_valid && rd_ready) {
      rd_reg_ = acc_[want.acc_rd_row];
    }
    if (!rst && want.mem_req_valid && mem_ready) {
      writes_.push_back({want.mem_req_addr, want.mem_req_data});
    }

    dut_.clk = 1;
    dut_.eval();
    model_.tick(in, rst);
    ++cycle_;
    return want;
  }

  void check(const CmuCWriter::Outputs& want) const {
    require(bool(dut_.store_ready) == want.store_ready, "store_ready parity");
    require(bool(dut_.store_done_valid) == want.store_done_valid, "store_done_valid parity");
    if (want.store_done_valid) require(dut_.store_done_tag == want.store_done_tag, "store_done_tag parity");
    require(bool(dut_.acc_rd_valid) == want.acc_rd_valid, "acc_rd_valid parity");
    if (want.acc_rd_valid) require(dut_.acc_rd_row == want.acc_rd_row, "acc_rd_row parity");
    require(bool(dut_.mem_req_valid) == want.mem_req_valid, "mem_req_valid parity");
    if (want.mem_req_valid) {
      require(dut_.mem_req_addr == want.mem_req_addr, "mem_req_addr parity: rtl " + hex(dut_.mem_req_addr) +
              " model " + hex(want.mem_req_addr));
      for (uint32_t i = 0; i < DIM; ++i) {
        require(dut_.mem_req_data[i] == want.mem_req_data[i], "mem_req_data parity");
      }
      require(dut_.mem_req_rw, "memory request is not a write");
      require(dut_.mem_req_byteen == ~0ull, "byte enable not full");
      require(dut_.mem_req_attr_zero && dut_.mem_req_tag_zero, "attr or tag not zero");
    }
    require(dut_.mem_rsp_ready, "rsp_ready low");
    require(bool(dut_.busy) == want.busy, "busy parity");
    require(bool(dut_.protocol_error) == want.protocol_error, "protocol_error parity");
  }

  std::deque<Write>& writes() { return writes_; }
  uint64_t cycle() const { return cycle_; }

private:
  mutable VVX_cmu_cwriter_top dut_;
  CmuCWriter model_;
  std::vector<std::vector<uint32_t>> acc_;
  std::vector<uint32_t> rd_reg_;
  std::deque<Write> writes_;
  uint64_t cycle_ = 0;
};

CmuCWriter::StoreOp random_op(Gen& gen, uint32_t tag) {
  CmuCWriter::StoreOp op;
  op.m = gen.chance(3) ? 1 + gen.below(DIM) : 1 + gen.below(TILE_M);
  op.n_chunks = 1 + gen.below(N_CHUNKS);
  op.acc_stride = gen.chance(2) ? N_CHUNKS : op.n_chunks + gen.below(3);
  uint32_t acc_span = (op.m - 1) * op.acc_stride + op.n_chunks;
  op.acc_addr = acc_span <= ACC_ROWS ? gen.below(ACC_ROWS - acc_span + 1) : gen.below(ACC_ROWS);
  op.dst_stride = LINE * (op.n_chunks + gen.below(64));
  uint64_t span = uint64_t(op.m - 1) * op.dst_stride + op.n_chunks * LINE;
  op.dst_addr = (uint64_t(gen.u32()) % ((1ull << 32) - span)) & ~uint64_t(LINE - 1);
  op.tag = tag;
  return op;
}

// Run one op to completion; returns cycles from acceptance to done.
uint64_t run_op(Testbench& tb, Gen& gen, const CmuCWriter::StoreOp& op, uint32_t rd_stall, uint32_t mem_stall) {
  auto& acc = tb.acc();
  // expected writes, taken from the accumulator as it is now
  std::vector<Write> want;
  for (uint32_t i = 0; i < op.m; ++i) {
    for (uint32_t j = 0; j < op.n_chunks; ++j) {
      uint64_t byte = op.dst_addr + uint64_t(i) * op.dst_stride + uint64_t(j) * LINE;
      uint32_t row = (op.acc_addr + i * op.acc_stride + j) % ACC_ROWS;
      want.push_back({(byte / LINE) & ((1ull << MEM_ADDR_W) - 1), acc[row]});
    }
  }
  tb.writes().clear();
  bool offered = false, done = false;
  uint64_t accepted_at = 0, done_at = 0;
  uint32_t mem_hold = 0;
  while (!done) {
    bool valid = !offered && (rd_stall == 0 || !gen.chance(3));
    bool rd_ready = rd_stall == 0 || !gen.chance(rd_stall);
    if (mem_hold > 0) {
      --mem_hold;
    } else if (mem_stall != 0 && gen.chance(mem_stall * 8)) {
      mem_hold = 1 + gen.below(40);    // a long stall now and then
    }
    bool mem_ready = mem_hold == 0 && (mem_stall == 0 || !gen.chance(mem_stall));
    auto o = tb.step(valid, op, rd_ready, mem_ready);
    if (valid && o.store_ready) {
      offered = true;
      accepted_at = tb.cycle() - 1;
    }
    if (o.store_done_valid) {
      tb.require(offered, "done before the op was accepted");
      tb.require(o.store_done_tag == op.tag, "done tag " + hex(o.store_done_tag));
      tb.require(tb.writes().size() == want.size(),
                 "done after " + std::to_string(tb.writes().size()) + " of " + std::to_string(want.size()) + " writes");
      done = true;
      done_at = tb.cycle() - 1;
    }
    tb.require(tb.writes().size() <= want.size(), "too many writes");
    tb.require(tb.cycle() < 50'000'000, "timeout");
  }
  for (size_t k = 0; k < want.size(); ++k) {
    const auto& w = tb.writes()[k];
    tb.require(w.line == want[k].line, "write " + std::to_string(k) + " to line " + hex(w.line) +
               ", expected " + hex(want[k].line));
    tb.require(w.data == want[k].data, "write " + std::to_string(k) + " data differs from the accumulator row");
  }
  return done_at - accepted_at;
}

void posted_completion() {
  Testbench tb;
  CmuCWriter::StoreOp idle;
  tb.step(false, idle, false, false, true);
  CmuCWriter::StoreOp op{7, 4, 2, 2, 0x10000000ull, 3 * LINE, 0xcafe};
  std::map<uint64_t, std::vector<uint32_t>> expected, visible;
  for (uint32_t i = 0; i < op.m; ++i) {
    for (uint32_t j = 0; j < op.n_chunks; ++j) {
      auto& row = tb.acc()[op.acc_addr + i * op.acc_stride + j];
      for (uint32_t k = 0; k < DIM; ++k) {
        row[k] = 0x10000 + i * 0x100 + j * DIM + k;
      }
      const uint64_t line = op.dst_addr / LINE + i * (op.dst_stride / LINE) + j;
      expected[line] = row;
      visible[line] = std::vector<uint32_t>(DIM, 0xdeadbeef);
    }
  }
  const auto stale = visible;
  tb.require(tb.step(true, op, true, false).store_ready, "posted store accepted");
  const uint32_t lines = op.m * op.n_chunks;
  while (tb.writes().size() < lines - 1) {
    auto o = tb.step(false, idle, true, true);
    tb.require(!o.store_done_valid, "store cannot retire before its final write");
    tb.require(tb.cycle() < 100, "posted store timeout");
  }
  auto held = tb.step(false, idle, true, false);
  tb.require(held.mem_req_valid, "final write offered");
  for (uint32_t i = 0; i < 32; ++i) {
    auto o = tb.step(false, idle, true, false);
    tb.require(o.mem_req_valid && o.mem_req_addr == held.mem_req_addr
               && o.mem_req_data == held.mem_req_data, "final write stable under backpressure");
    tb.require(!o.store_done_valid && o.busy && !o.store_ready, "stalled final write cannot retire");
    tb.require(tb.writes().size() == lines - 1, "stalled write was not accepted");
  }
  auto o = tb.step(false, idle, true, true);
  tb.require(o.store_done_valid && o.store_done_tag == op.tag && tb.writes().size() == lines,
             "retirement coincides with final acceptance without a response");
  tb.require(visible == stale, "retirement leaves posted writes pending in the sink");

  // The sink owns copies, so accumulator reuse must not alter pending writes.
  for (auto& row : tb.acc()) {
    for (auto& value : row) {
      value = 0xbaadf00d;
    }
  }
  for (uint32_t i = 0; i < 32; ++i) {
    o = tb.step(false, idle, true, false);
    tb.require(o.store_ready && !o.busy && !o.store_done_valid && !o.mem_req_valid && !o.acc_rd_valid,
               "writer stays idle after its single retirement pulse");
  }
  while (!tb.writes().empty()) {
    const auto w = tb.writes().front();
    tb.writes().pop_front();
    auto it = expected.find(w.line);
    tb.require(it != expected.end() && it->second == w.data, "posted write retains its captured data");
    visible[w.line] = w.data;
    tb.require(!tb.step(false, idle, true, true).store_done_valid, "sink drain does not repeat retirement");
  }
  tb.require(visible == expected, "test sink contains all C lines after explicit drain");
  std::cout << "PASS: posted STORE retirement, final-beat backpressure and accumulator reuse\n";
}

void reset_posted_store() {
  Testbench tb;
  CmuCWriter::StoreOp idle;
  tb.step(false, idle, false, false, true);
  CmuCWriter::StoreOp op{0, N_CHUNKS, 2, 2, 0x20000000ull, N_CHUNKS * LINE, 0xabcd};
  tb.acc()[0] = std::vector<uint32_t>(DIM, 0x12345678);
  tb.require(tb.step(true, op, true, false).store_ready, "reset case store accepted");
  while (tb.writes().empty()) {
    auto o = tb.step(false, idle, true, true);
    tb.require(!o.store_done_valid, "partial store has not retired");
    tb.require(tb.cycle() < 100, "reset case timeout");
  }
  const auto accepted = tb.writes().front();
  tb.step(false, idle, false, false, true);
  for (uint32_t i = 0; i < 16; ++i) {
    auto o = tb.step(false, idle, true, true);
    tb.require(o.store_ready && !o.busy && !o.store_done_valid && !o.mem_req_valid,
               "reset aborts unretired work without a successful completion");
    tb.require(tb.writes().size() == 1 && tb.writes().front().line == accepted.line
               && tb.writes().front().data == accepted.data, "reset cannot retract an accepted write");
  }
  tb.writes().clear();
  Gen gen(19);
  op.tag += 1;
  run_op(tb, gen, op, 0, 0);
  std::cout << "PASS: reset aborts partial STORE while accepted writes remain pending\n";
}

} // namespace

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    posted_completion();
    reset_posted_store();
    uint64_t ops = 0, lines = 0, cycles = 0;
    for (uint32_t seed : {3u, 77u, 0xfeedu}) {
      Gen gen(seed);
      Testbench tb;
      CmuCWriter::StoreOp idle;
      tb.step(false, idle, false, false, true);
      tb.step(false, idle, false, false, true);
      for (uint32_t k = 0; k < 60; ++k) {
        for (auto& r : tb.acc()) for (auto& x : r) x = gen.u32();   // fresh data per op
        auto op = random_op(gen, (seed << 8) + k);
        uint32_t rd_stall = (k % 3 == 0) ? 0 : 2 + gen.below(4);
        uint32_t mem_stall = (k % 2 == 0) ? 0 : 2 + gen.below(4);
        run_op(tb, gen, op, rd_stall, mem_stall);
        ++ops;
        lines += op.m * op.n_chunks;
        for (uint32_t g = gen.below(4); g > 0; --g) tb.step(false, idle, true, true);
      }
      // Throughput: full tile, nothing stalls.
      CmuCWriter::StoreOp full{0, N_CHUNKS, TILE_M, N_CHUNKS, 0x10000000ull, N_CHUNKS * LINE * 2, 0xabc};
      uint64_t lat = run_op(tb, gen, full, 0, 0);
      tb.require(lat == uint64_t(TILE_M) * N_CHUNKS + 2,
                 "full-tile store took " + std::to_string(lat) + " cycles, expected " +
                 std::to_string(TILE_M * N_CHUNKS + 2));
      ++ops;
      lines += TILE_M * N_CHUNKS;
      // Malformed op: misaligned destination.
      CmuCWriter::StoreOp bad{0, N_CHUNKS, 4, 1, 0x20, 64, 0xbad};
      tb.writes().clear();
      auto o = tb.step(true, bad, true, true);
      tb.require(o.store_ready, "malformed op not accepted");
      o = tb.step(false, idle, true, true);
      tb.require(o.store_done_valid && o.store_done_tag == 0xbad, "malformed op did not complete");
      tb.require(o.protocol_error, "malformed op did not set protocol_error");
      tb.require(tb.writes().empty(), "malformed op wrote memory");
      cycles += tb.cycle();
    }
    std::cout << "PASS: CMU C writer, " << ops << " store ops, " << lines
              << " line writes checked, " << cycles << " cycles RTL = model; full tile "
              << TILE_M * N_CHUNKS << " lines in " << TILE_M * N_CHUNKS + 2 << " cycles\n";
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
