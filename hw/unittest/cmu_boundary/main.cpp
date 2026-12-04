// CMU boundary test (joint): VX_cmu_operand_ingress + VX_cmu_sequencer
// (Person B) driving VX_cmu_datapath + VX_cmu_cwriter (Person A), one C tile
// at a time from DXA rows to memory.
//
// Each tile is one or more COMPUTE commands (the first overwrites the
// accumulator region, the rest add to it, as for K > TILE_K) and then a STORE
// of some of its chunks to a random destination. A producer reserves each
// operand slot, then sends its A and B rows as DXA-shaped 32-byte writes in
// random order (some split into two complementary byte masks), with `last` on
// each operand's final write. The sequencer acquires the landed slot, issues
// the 16 block ops, waits for their done tags and releases the slot; a STORE
// becomes one store op to the C writer, whose line writes go to a C++ memory.
//
// Checks: no protocol error in any block; completions in order with no error;
// the datapath and the C writer match their models every cycle when the
// models are fed what crossed the boundaries (SRAM write port, block ops,
// store ops, accumulator read port); memory holds exactly the reference C
// lines; the accumulator equals the reference at the end. A full-tile run
// (M = 128, K = 256, no random stalls) reports cycles per tile.

#include "VVX_cmu_boundary_top.h"
#include "cmu_cwriter.h"
#include "cmu_datapath.h"
#include <rvfloats.h>
#include <verilated.h>
#include <algorithm>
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

constexpr uint32_t DIM = 16, TILE_M = 128, TILE_N = 64, TILE_K = 64;
constexpr uint32_t KC = TILE_K / DIM, NC = TILE_N / DIM;
constexpr uint32_t BANK_ROWS = 512, ACC_ROWS = 512, LINE = 64;
constexpr uint32_t MEM_ADDR_W = 26;
constexpr uint32_t OP_COMPUTE = 2, OP_STORE = 3;

std::string hex(uint64_t v) {
  char buf[24];
  snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)v);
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

struct Stage {
  std::vector<std::vector<uint16_t>> a, b;   // A[m][k], B[k][n]
};

struct Beat {
  uint32_t addr;
  std::vector<uint8_t> bytes;
  uint32_t byteen;
  bool last;
};

struct Cmd {
  uint32_t opcode = OP_COMPUTE, tag = 0;
  uint32_t slot = 0, m = 0, acc_addr = 0;
  bool accumulate = false;
  int32_t stage = -1;                          // COMPUTE: index of its operands
  uint32_t n_chunks = 0, dst_stride = 0;       // STORE
  uint64_t dst_addr = 0;
};

// Inputs the test drives, and what it reads back before the edge.
struct Drive {
  bool fill_valid = false; uint32_t fill_slot = 0, fill_m = 0;
  bool dxa_valid = false; Beat beat{0, std::vector<uint8_t>(32, 0), 0, false};
  bool cmd_valid = false; Cmd cmd{};
  bool completion_ready = false;
  bool acc_rd_valid = false; uint32_t acc_rd_row = 0;
  bool mem_ready = false;
};
struct Seen {
  bool fill_ready, dxa_ready, cmd_ready, completion_valid, busy, acc_rd_ready;
  uint32_t completion_tag, completion_error;
  std::vector<uint32_t> acc_rd_data;
  bool block_accepted = false, first_block = false, partial_write = false, sram_write = false;
};

class Testbench {
public:
  explicit Testbench(bool defer_writes = false) : defer_writes_(defer_writes) {}

  void require(bool cond, const std::string& msg) const {
    if (!cond) throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + msg);
  }

  std::map<uint64_t, std::vector<uint32_t>>& memory() { return memory_; }
  uint64_t cycle() const { return cycle_; }
  size_t pending_writes() const { return posted_.size(); }
  void drain_writes() {
    while (!posted_.empty()) {
      const auto& write = posted_.front();
      memory_[write.first] = write.second;
      posted_.pop_front();
    }
  }

  Seen step(const Drive& d, bool rst = false) {
    dut_.clk = 0;
    dut_.reset = rst;
    dut_.fill_valid = d.fill_valid;
    dut_.fill_slot = d.fill_slot;
    dut_.fill_m = d.fill_m;
    dut_.dxa_valid = d.dxa_valid;
    dut_.dxa_addr = d.beat.addr;
    for (uint32_t w = 0; w < 8; ++w) {
      uint32_t v;
      std::memcpy(&v, &d.beat.bytes[4 * w], 4);
      dut_.dxa_data[w] = v;
    }
    dut_.dxa_byteen = d.beat.byteen;
    dut_.dxa_last = d.beat.last;
    dut_.cmd_valid = d.cmd_valid;
    dut_.cmd_opcode = d.cmd.opcode;
    dut_.cmd_tag = d.cmd.tag;
    dut_.cmd_slot = d.cmd.slot;
    dut_.cmd_m = d.cmd.m;
    dut_.cmd_acc_addr = d.cmd.acc_addr;
    dut_.cmd_accumulate = d.cmd.accumulate;
    dut_.cmd_n_chunks = d.cmd.n_chunks;
    dut_.cmd_dst_addr = d.cmd.dst_addr;
    dut_.cmd_dst_stride = d.cmd.dst_stride;
    dut_.completion_ready = d.completion_ready;
    dut_.acc_rd_valid = d.acc_rd_valid;
    dut_.acc_rd_row = d.acc_rd_row;
    dut_.mem_req_ready = d.mem_ready;
    dut_.eval();

    // Replay the boundaries into the datapath model ...
    CmuDatapath::Inputs in;
    in.wr_valid = dut_.obs_wr_valid;
    in.wr_addr = dut_.obs_wr_addr;
    in.wr_data.resize(32);
    for (uint32_t w = 0; w < 8; ++w) {
      uint32_t v = dut_.obs_wr_data[w];
      std::memcpy(&in.wr_data[4 * w], &v, 4);
    }
    in.wr_byteen = dut_.obs_wr_byteen;
    in.block_valid = dut_.obs_block_valid;
    in.block.a_addr = dut_.obs_block_a_addr;
    in.block.a_stride = dut_.obs_block_a_stride;
    in.block.b_addr = dut_.obs_block_b_addr;
    in.block.b_stride = dut_.obs_block_b_stride;
    in.block.acc_addr = dut_.obs_block_acc_addr;
    in.block.acc_stride = dut_.obs_block_acc_stride;
    in.block.m = dut_.obs_block_m;
    in.block.accumulate = dut_.obs_block_accumulate;
    in.block.tag = dut_.obs_block_tag;
    in.acc_rd_valid = dut_.obs_acc_rd_valid;
    in.acc_rd_row = dut_.obs_acc_rd_row;
    auto want = dp_.outputs(in);

    // ... and into the C writer model.
    CmuCWriter::Inputs cin;
    cin.store_valid = dut_.obs_store_valid;
    cin.store.acc_addr = dut_.obs_store_acc_addr;
    cin.store.acc_stride = dut_.obs_store_acc_stride;
    cin.store.m = dut_.obs_store_m;
    cin.store.n_chunks = dut_.obs_store_n_chunks;
    cin.store.dst_addr = dut_.obs_store_dst_addr;
    cin.store.dst_stride = dut_.obs_store_dst_stride;
    cin.store.tag = dut_.obs_store_tag;
    cin.acc_rd_ready = want.acc_rd_ready;
    cin.acc_rd_data = want.acc_rd_data;
    cin.mem_req_ready = d.mem_ready;
    auto cw = cw_.outputs(cin);

    if (!rst) {
      require(bool(dut_.obs_wr_ready) == want.wr_ready, "wr_ready: datapath != model");
      require(bool(dut_.obs_block_ready) == want.block_ready, "block_ready: datapath != model");
      require(bool(dut_.obs_done_valid) == want.block_done_valid, "done_valid: datapath != model");
      if (want.block_done_valid) require(dut_.obs_done_tag == want.block_done_tag, "done_tag: datapath != model");
      for (uint32_t i = 0; i < DIM; ++i) {
        require(dut_.acc_rd_data[i] == want.acc_rd_data[i], "acc_rd_data: datapath != model");
      }
      require(bool(dut_.obs_store_ready) == cw.store_ready, "store_ready: C writer != model");
      require(bool(dut_.obs_store_done_valid) == cw.store_done_valid, "store_done_valid: C writer != model");
      if (cw.store_done_valid) require(dut_.obs_store_done_tag == cw.store_done_tag, "store_done_tag: C writer != model");
      require(bool(dut_.obs_cw_rd_valid) == cw.acc_rd_valid, "acc read valid: C writer != model");
      if (cw.acc_rd_valid) require(dut_.obs_cw_rd_row == cw.acc_rd_row, "acc read row: C writer != model");
      require(bool(dut_.mem_req_valid) == cw.mem_req_valid, "mem_req_valid: C writer != model");
      if (cw.mem_req_valid) {
        require(dut_.mem_req_addr == cw.mem_req_addr, "mem_req_addr: C writer != model");
        for (uint32_t i = 0; i < DIM; ++i) require(dut_.mem_req_data[i] == cw.mem_req_data[i], "mem_req_data: C writer != model");
        require(dut_.mem_req_rw && dut_.mem_req_byteen == ~0ull, "C write not a full-line write");
      }
      require(!dut_.ingress_error, "ingress protocol_error");
      require(!dut_.sequencer_error, "sequencer protocol_error");
      require(!dut_.datapath_error, "datapath protocol_error");
      require(!dut_.cwriter_error, "C writer protocol_error");
      if (cw.mem_req_valid && d.mem_ready) {
        posted_.push_back({cw.mem_req_addr, cw.mem_req_data});
        if (!defer_writes_) {
          drain_writes();
        }
      }
    }

    Seen s;
    s.fill_ready = dut_.fill_ready;
    s.dxa_ready = dut_.dxa_ready;
    s.cmd_ready = dut_.cmd_ready;
    s.completion_valid = dut_.completion_valid;
    s.completion_tag = dut_.completion_tag;
    s.completion_error = dut_.completion_error;
    s.busy = dut_.busy;
    s.acc_rd_ready = dut_.acc_rd_ready;
    s.acc_rd_data.assign(want.acc_rd_data.begin(), want.acc_rd_data.end());
    s.block_accepted = in.block_valid && want.block_ready;
    s.first_block = s.block_accepted && (in.block.tag & 0xff) == 0;
    s.sram_write = in.wr_valid && want.wr_ready;
    s.partial_write = s.sram_write && in.wr_byteen != 0xffffffffu;

    dut_.clk = 1;
    dut_.eval();
    dp_.tick(in, rst);
    cw_.tick(cin, rst);
    ++cycle_;
    return s;
  }

private:
  VVX_cmu_boundary_top dut_;
  CmuDatapath dp_;
  CmuCWriter cw_{CmuCWriter::Config{DIM, TILE_M, NC, ACC_ROWS, 4, MEM_ADDR_W}};
  std::map<uint64_t, std::vector<uint32_t>> memory_;
  std::deque<std::pair<uint64_t, std::vector<uint32_t>>> posted_;
  bool defer_writes_;
  uint64_t cycle_ = 0;
};

// All beats of one stage: A rows m < M, then B, each operand shuffled, some
// rows split into two complementary masks, `last` on each operand's final beat;
// the two operands interleaved at random.
std::deque<Beat> stage_beats(uint32_t slot, uint32_t m_rows, const Stage& st, Gen& gen) {
  auto build = [&](bool is_b) {
    std::vector<Beat> v;
    uint32_t rows = is_b ? TILE_K * NC : m_rows * KC;
    for (uint32_t r = 0; r < rows; ++r) {
      std::vector<uint8_t> bytes(32);
      if (is_b) std::memcpy(bytes.data(), &st.b[r / NC][(r % NC) * DIM], 32);
      else      std::memcpy(bytes.data(), &st.a[r / KC][(r % KC) * DIM], 32);
      uint32_t addr = slot * 2 * BANK_ROWS + (is_b ? BANK_ROWS : 0) + r;
      if (gen.chance(4)) {
        uint32_t mask;
        do { mask = gen.below(0xffffffffu); } while (mask == 0 || mask == 0xffffffffu);
        v.push_back({addr, bytes, mask, false});
        v.push_back({addr, bytes, ~mask, false});
      } else {
        v.push_back({addr, bytes, 0xffffffffu, false});
      }
    }
    for (size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[gen.below(i)]);
    v.back().last = true;
    return v;
  };
  auto a = build(false), b = build(true);
  std::deque<Beat> out;
  size_t ia = 0, ib = 0;
  while (ia < a.size() || ib < b.size()) {
    bool take_a = ib == b.size() || (ia < a.size() && gen.chance(2));
    out.push_back(take_a ? a[ia++] : b[ib++]);
  }
  return out;
}

struct Totals {
  uint64_t tiles = 0, computes = 0, stores = 0, blocks = 0, acc_rows = 0, lines = 0, cycles = 0;
  uint64_t writes = 0, partial = 0;
  std::vector<int64_t> gaps;        // full-tile run: array idle between COMPUTEs of a tile
  uint64_t tile_cycles = 0;         // full-tile run: first block of the first tile .. last completion
};

// full_tile: every tile M = 128, K = 256 (4 COMPUTEs), all 4 chunks stored,
// no random stalls, to measure the steady-state cost of a tile.
void run(uint32_t seed, uint32_t ntiles, Totals& tot, bool full_tile = false, bool defer_writes = false) {
  Gen gen(seed);
  Testbench tb(defer_writes);
  Drive idle;
  tb.step(idle, true);
  tb.step(idle, true);

  // Tiles -> commands.
  std::vector<Cmd> cmds;
  std::vector<uint32_t> stage_cmd;   // stage -> its COMPUTE command
  for (uint32_t t = 0; t < ntiles; ++t) {
    uint32_t m = full_tile ? TILE_M : gen.chance(3) ? 1 + gen.below(DIM) : 1 + gen.below(TILE_M);
    uint32_t acc_addr = (full_tile || defer_writes) ? 0 : gen.below(ACC_ROWS - m * NC + 1);
    uint32_t passes = full_tile ? 4 : 1 + gen.below(3);
    for (uint32_t p = 0; p < passes; ++p) {
      Cmd c;
      c.opcode = OP_COMPUTE;
      c.slot = stage_cmd.size() % 2;
      c.m = m;
      c.acc_addr = acc_addr;
      c.accumulate = p > 0;
      c.stage = int32_t(stage_cmd.size());
      stage_cmd.push_back(cmds.size());
      cmds.push_back(c);
    }
    Cmd s;
    s.opcode = OP_STORE;
    s.m = m;
    s.acc_addr = acc_addr;
    s.n_chunks = full_tile ? NC : (gen.chance(3) ? 1 + gen.below(NC) : NC);
    s.dst_stride = LINE * (s.n_chunks + (full_tile ? 0 : gen.below(8)));
    s.dst_addr = 0x40000000ull + uint64_t(t) * 0x40000 + uint64_t(gen.below(64)) * LINE;
    cmds.push_back(s);
  }
  for (uint32_t i = 0; i < cmds.size(); ++i) cmds[i].tag = 0x1000 + i;
  const uint32_t nstages = stage_cmd.size();

  std::vector<Stage> stages(nstages);
  for (auto& st : stages) {
    st.a.assign(TILE_M, std::vector<uint16_t>(TILE_K));
    st.b.assign(TILE_K, std::vector<uint16_t>(TILE_N));
    for (auto& r : st.a) for (auto& x : r) x = gen.fp16();
    for (auto& r : st.b) for (auto& x : r) x = gen.fp16();
  }

  // Reference: accumulator after every command, and memory after every store.
  std::vector<std::vector<uint32_t>> ref(ACC_ROWS, std::vector<uint32_t>(DIM, 0));
  std::vector<bool> written(ACC_ROWS, false);
  std::map<uint64_t, std::vector<uint32_t>> ref_mem;
  for (const auto& c : cmds) {
    if (c.opcode == OP_STORE) {
      for (uint32_t i = 0; i < c.m; ++i) {
        for (uint32_t j = 0; j < c.n_chunks; ++j) {
          uint64_t line = ((c.dst_addr + uint64_t(i) * c.dst_stride) / LINE + j) & ((1ull << MEM_ADDR_W) - 1);
          ref_mem[line] = ref[c.acc_addr + i * NC + j];
        }
      }
      continue;
    }
    const auto& st = stages[c.stage];
    for (uint32_t kb = 0; kb < KC; ++kb) {
      for (uint32_t nb = 0; nb < NC; ++nb) {
        bool acc = c.accumulate || kb != 0;
        for (uint32_t m = 0; m < c.m; ++m) {
          uint32_t row = c.acc_addr + m * NC + nb;
          for (uint32_t col = 0; col < DIM; ++col) {
            uint32_t s = 0;
            for (uint32_t r = 0; r < DIM; ++r) {
              s = cmu_mac(st.a[m][kb * DIM + r], st.b[kb * DIM + r][nb * DIM + col], s);
            }
            ref[row][col] = acc ? rv_fadd_s(ref[row][col], s, 0, nullptr) : s;
          }
          written[row] = true;
        }
      }
    }
  }

  // Producer: fill(stage s), then its beats, in stage order; commands in order.
  uint32_t next_stage = 0, next_cmd = 0, next_done = 0;
  std::deque<Beat> beats;
  bool beats_pending = false, hold_dxa = false, hold_cmd = false;
  int64_t prev_first = -1, first_block_cycle = -1;
  uint32_t computes_in_tile = 0;
  uint32_t retired_stores = 0;
  bool reused_while_posted = false;
  size_t expected_posted = 0;
  Drive d;
  while (next_done < cmds.size()) {
    d.fill_valid = false;
    d.acc_rd_valid = false;
    if (!beats_pending && next_stage < nstages) {
      const Cmd& c = cmds[stage_cmd[next_stage]];
      d.fill_valid = true;
      d.fill_slot = c.slot;
      d.fill_m = c.m;
    }
    if (!hold_dxa) {
      d.dxa_valid = !beats.empty() && (full_tile || !gen.chance(4));
      if (d.dxa_valid) d.beat = beats.front();
    }
    if (!hold_cmd) {
      bool ready_to_send = next_cmd < cmds.size() &&
          (cmds[next_cmd].opcode == OP_STORE || cmds[next_cmd].stage < int32_t(next_stage));
      d.cmd_valid = ready_to_send && (full_tile || !gen.chance(3));
      if (d.cmd_valid) d.cmd = cmds[next_cmd];
    }
    d.completion_ready = full_tile || !gen.chance(4);
    d.mem_ready = full_tile || !gen.chance(3);
    if (!full_tile && gen.chance(8)) {
      d.acc_rd_valid = true;
      d.acc_rd_row = gen.below(ACC_ROWS);
    }

    Seen s = tb.step(d);
    if (defer_writes && s.block_accepted && retired_stores != 0 && tb.pending_writes() != 0) {
      reused_while_posted = true;
    }
    tot.blocks += s.block_accepted;
    tot.writes += s.sram_write;
    tot.partial += s.partial_write;
    if (full_tile && s.first_block) {
      int64_t now = int64_t(tb.cycle()) - 1;
      if (first_block_cycle < 0) first_block_cycle = now;
      if (prev_first >= 0 && computes_in_tile > 0) {
        tot.gaps.push_back(now - prev_first - int64_t(KC * NC * TILE_M));
      }
      prev_first = now;
      computes_in_tile = (computes_in_tile + 1) % 4;
    }

    if (d.fill_valid && s.fill_ready) {
      const Cmd& c = cmds[stage_cmd[next_stage]];
      beats = stage_beats(c.slot, c.m, stages[next_stage], gen);
      beats_pending = true;
      ++next_stage;
    }
    hold_dxa = d.dxa_valid && !s.dxa_ready;
    if (d.dxa_valid && s.dxa_ready) {
      beats.pop_front();
      if (beats.empty()) beats_pending = false;
    }
    hold_cmd = d.cmd_valid && !s.cmd_ready;
    if (d.cmd_valid && s.cmd_ready) ++next_cmd;
    if (s.completion_valid && d.completion_ready) {
      tb.require(next_done < cmds.size() && s.completion_tag == cmds[next_done].tag,
                 "completion tag " + hex(s.completion_tag) + " out of order");
      tb.require(s.completion_error == 0, "completion error " + std::to_string(s.completion_error));
      if (defer_writes && cmds[next_done].opcode == OP_STORE) {
        ++retired_stores;
        expected_posted += cmds[next_done].m * cmds[next_done].n_chunks;
        tb.require(tb.memory().empty() && tb.pending_writes() == expected_posted,
                   "STORE retirement precedes visibility of exactly its accepted writes");
      }
      ++next_done;
      if (next_done == cmds.size() && full_tile) tot.tile_cycles = tb.cycle() - 1 - first_block_cycle;
    }
    tb.require(tb.cycle() < 20'000'000, "timeout: stage " + std::to_string(next_stage) + " cmd " +
               std::to_string(next_cmd) + " done " + std::to_string(next_done));
  }

  if (defer_writes) {
    tb.require(reused_while_posted, "later COMPUTE reuses accumulator with earlier STORE writes pending");
    for (uint32_t i = 0; i < 32; ++i) {
      auto s = tb.step(Drive());
      tb.require(!s.busy && !s.completion_valid, "all commands retire without waiting for sink drain");
      tb.require(tb.memory().empty() && tb.pending_writes() == expected_posted, "writes remain buffered");
    }
    // This is test-environment progress, not an implementation of a software fence.
    tb.drain_writes();
  }

  // Memory: exactly the reference lines after the sink has drained.
  auto& mem = tb.memory();
  tb.require(mem.size() == ref_mem.size(), std::to_string(mem.size()) + " lines written, expected " +
             std::to_string(ref_mem.size()));
  for (const auto& [line, data] : ref_mem) {
    auto it = mem.find(line);
    tb.require(it != mem.end(), "line " + hex(line) + " never written");
    for (uint32_t c = 0; c < DIM; ++c) {
      tb.require(it->second[c] == data[c], "line " + hex(line) + " word " + std::to_string(c) + ": got " +
                 hex(it->second[c]) + ", reference " + hex(data[c]));
    }
  }

  // Accumulator read back.
  for (uint32_t row = 0; row < ACC_ROWS; ++row) {
    Drive r;
    r.acc_rd_valid = true;
    r.acc_rd_row = row;
    auto s = tb.step(r);
    tb.require(s.acc_rd_ready, "accumulator read refused while idle");
    auto s2 = tb.step(Drive());
    if (written[row]) {
      for (uint32_t c = 0; c < DIM; ++c) {
        tb.require(s2.acc_rd_data[c] == ref[row][c],
                   "acc row " + std::to_string(row) + " col " + std::to_string(c) + ": got " +
                   hex(s2.acc_rd_data[c]) + ", reference " + hex(ref[row][c]));
      }
      ++tot.acc_rows;
    }
  }
  tot.tiles += ntiles;
  for (const auto& c : cmds) (c.opcode == OP_STORE ? tot.stores : tot.computes) += 1;
  tot.lines += ref_mem.size();
  tot.cycles += tb.cycle();
}

} // namespace

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    Totals tot;
    for (uint32_t seed : {7u, 1234u, 0xbeefu}) {
      run(seed, 8, tot);
    }
    Totals perf;
    run(99, 3, perf, true);
    Totals posted;
    run(2026, 3, posted, false, true);
    std::cout << "PASS: CMU boundary retires " << posted.stores << " STOREs before sink drain; "
              << posted.lines << " buffered C lines survive accumulator reuse\n";
    std::cout << "PASS: CMU boundary (ingress + sequencer -> datapath + C writer), " << tot.tiles << " tiles, "
              << tot.computes << " COMPUTE + " << tot.stores << " STORE commands, " << tot.blocks
              << " block ops, " << tot.writes << " SRAM writes (" << tot.partial << " partial), " << tot.lines
              << " C lines in memory and " << tot.acc_rows << " accumulator rows equal the reference, "
              << tot.cycles << " cycles datapath and C writer = models\n";
    uint64_t work = 3ull * 4 * KC * NC * TILE_M;
    std::cout << "  full tiles (M = 128, K = 256, N = 64, operands landed early): array idle";
    for (auto g : perf.gaps) std::cout << ' ' << g;
    std::cout << " cycles between COMPUTEs; 3 tiles in " << perf.tile_cycles << " cycles for " << work
              << " cycles of array work (" << (100 * work / perf.tile_cycles) << "%)\n";
    if (tot.partial == 0) {
      std::cerr << "FAIL: no partial writes exercised\n";
      return 1;
    }
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
