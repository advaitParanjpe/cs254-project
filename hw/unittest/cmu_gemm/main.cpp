// CMU GEMM run: a whole C = A x B (fp16 in, fp32 out) through the unit's RTL
// (the cmu_boundary top: ingress + sequencer + datapath + C writer), fed by a
// model of the socket's DXA engine. Cycle counts for the preliminary
// equal-MAC comparison, ahead of the SimX integration.
//
// Kernel (cmu_design.md 3.2) with no software cost: for each 128 x 64 C tile
// (row-major tile order), K / 64 COMPUTEs, the first overwriting the
// accumulator, then one STORE of the tile into C. Stage g uses operand slot
// g % 2. The producer reserves each stage's slot (fill) as soon as the
// ingress takes it, and sends each command once its stage is reserved, so the
// sequencer's queue never runs dry for want of a command.
//
// DXA model (SimX DxaCore with one worker, as at 4 cores): the A and then the
// B transfer of each stage, one transfer at a time. One 64-byte line read is
// issued per cycle while fewer than `inflight` are outstanding; each returns
// `lat` cycles after issue; lines drain in issue order as two 32-byte beats,
// one beat per cycle, held back by the ingress while their slot is busy. The
// next transfer issues its first read the cycle after the last beat drains.
// The C writer's memory port takes one line per cycle.
//
// Check: no protocol error, completions in order without error, every C line
// written once, C equal to a reference computed in the array's order.
//
// -t FILE writes a port trace for gate-level power (cmu_design.md 8.7): one
// line per clock edge, after the inputs for that edge are set, with every
// input the run drives and the outputs it reads, in hex. A header line names
// the fields; an output written name@valid is compared only when valid is 1.

#include "VVX_cmu_boundary_top.h"
#include "cmu_pe.h"
#include <rvfloats.h>
#include <verilated.h>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vortex;

namespace {

constexpr uint32_t DIM = 16, TILE_M = 128, TILE_N = 64, TILE_K = 64;
constexpr uint32_t KC = TILE_K / DIM, NC = TILE_N / DIM;
constexpr uint32_t BANK_ROWS = 512, LINE = 64, MACS = DIM * DIM;
constexpr uint32_t OP_COMPUTE = 2, OP_STORE = 3;
constexpr uint64_t C_BASE = 0x40000000ull;

struct Options {
  uint32_t m = 256, n = 256, k = 256;
  uint32_t inflight = 8, lat = 35;
  uint32_t seed = 1;
  bool check = true;
  std::string trace;
};

struct Cmd {
  uint32_t opcode = OP_COMPUTE, tag = 0, slot = 0, acc_addr = 0;
  bool accumulate = false;
  int32_t stage = -1;
  uint64_t dst_addr = 0;
  uint32_t dst_stride = 0;
};

class Gemm {
public:
  explicit Gemm(const Options& o) : o_(o) {
    tiles_m_ = o.m / TILE_M;
    tiles_n_ = o.n / TILE_N;
    stages_per_tile_ = o.k / TILE_K;
    std::mt19937 rng(o.seed);
    auto fp16 = [&]() {   // normal values of magnitude 1/8 .. 4
      return uint16_t(((rng() & 1) << 15) | ((12 + rng() % 5) << 10) | (rng() & 0x3ff));
    };
    a_.resize(size_t(o.m) * o.k);
    b_.resize(size_t(o.k) * o.n);
    for (auto& x : a_) x = fp16();
    for (auto& x : b_) x = fp16();
    c_.assign(size_t(o.m) * o.n, 0);
    c_written_.assign(size_t(o.m) * o.n / DIM, 0);

    for (uint32_t t = 0; t < tiles_m_ * tiles_n_; ++t) {
      uint32_t mt = t / tiles_n_, nt = t % tiles_n_;
      for (uint32_t ks = 0; ks < stages_per_tile_; ++ks) {
        Cmd c;
        c.stage = int32_t(t * stages_per_tile_ + ks);
        c.slot = uint32_t(c.stage) % 2;
        c.accumulate = ks > 0;
        cmds_.push_back(c);
      }
      Cmd s;
      s.opcode = OP_STORE;
      s.dst_addr = C_BASE + (uint64_t(mt) * TILE_M * o.n + uint64_t(nt) * TILE_N) * 4;
      s.dst_stride = o.n * 4;
      cmds_.push_back(s);
    }
    for (uint32_t i = 0; i < cmds_.size(); ++i) cmds_[i].tag = 0x1000 + i;
    nstages_ = tiles_m_ * tiles_n_ * stages_per_tile_;
    if (!o.trace.empty()) {
      trace_.open(o.trace);
      if (!trace_) throw std::runtime_error("cannot open " + o.trace);
      trace_ << "# in reset fill_valid fill_slot fill_m dxa_valid dxa_addr dxa_data dxa_byteen dxa_last"
                " cmd_valid cmd_opcode cmd_tag cmd_slot cmd_m cmd_acc_addr cmd_accumulate cmd_n_chunks"
                " cmd_dst_addr cmd_dst_stride completion_ready acc_rd_valid acc_rd_row mem_req_ready"
                " ; out fill_ready dxa_ready cmd_ready slot_landed slot_busy busy completion_valid"
                " completion_tag@completion_valid completion_error@completion_valid mem_req_valid"
                " mem_req_rw@mem_req_valid mem_req_addr@mem_req_valid mem_req_data@mem_req_valid"
                " ingress_error sequencer_error datapath_error cwriter_error\n";
    }
  }

  void run() {
    reset();
    const uint64_t work = uint64_t(nstages_) * KC * NC * TILE_M;
    uint32_t next_fill = 0, next_cmd = 0, next_done = 0;
    uint32_t xfer = 0, issued = 0, beat = 0;
    std::deque<std::pair<uint32_t, uint64_t>> inflight;   // line, arrival cycle
    const uint32_t nxfers = 2 * nstages_;

    while (next_done < cmds_.size()) {
      const uint64_t now = cycle_;
      dut_.fill_valid = next_fill < nstages_;
      dut_.fill_slot = next_fill % 2;
      dut_.fill_m = TILE_M;

      bool dxa_valid = xfer < nxfers && !inflight.empty() && inflight.front().second <= now;
      dut_.dxa_valid = dxa_valid;
      if (dxa_valid) drive_beat(xfer, inflight.front().first, beat);

      bool cmd_valid = next_cmd < cmds_.size() &&
          (cmds_[next_cmd].opcode == OP_STORE || cmds_[next_cmd].stage < int32_t(next_fill));
      dut_.cmd_valid = cmd_valid;
      if (cmd_valid) drive_cmd(cmds_[next_cmd]);
      dut_.completion_ready = 1;
      dut_.acc_rd_valid = 0;
      dut_.mem_req_ready = 1;

      dut_.clk = 0;
      dut_.eval();
      if (trace_.is_open()) trace_line();

      require(!dut_.ingress_error && !dut_.sequencer_error && !dut_.datapath_error && !dut_.cwriter_error,
              "protocol error");
      bool fill_fire = dut_.fill_valid && dut_.fill_ready;
      bool dxa_fire = dxa_valid && dut_.dxa_ready;
      bool cmd_fire = cmd_valid && dut_.cmd_ready;
      if (dut_.obs_block_valid && dut_.obs_block_ready) {
        ++blocks_;
        if ((dut_.obs_block_tag & 0xff) == 0) first_block_.push_back(now);
      }
      if (dut_.mem_req_valid) capture_line();
      if (dut_.completion_valid) {
        require(next_done < cmds_.size() && dut_.completion_tag == cmds_[next_done].tag, "completion out of order");
        require(dut_.completion_error == 0, "completion error " + std::to_string(dut_.completion_error));
        ++next_done;
      }

      dut_.clk = 1;
      dut_.eval();
      ++cycle_;

      if (fill_fire) ++next_fill;
      if (cmd_fire) ++next_cmd;
      if (dxa_valid && !dut_.dxa_ready) ++dxa_held_;
      if (dxa_fire && ++beat == 2) {
        beat = 0;
        inflight.pop_front();
        dxa_bytes_ += LINE;
      }
      if (xfer < nxfers) {
        if (issued < lines(xfer) && inflight.size() < o_.inflight) {
          inflight.emplace_back(issued++, now + o_.lat);
        }
        if (issued == lines(xfer) && inflight.empty()) {
          ++xfer;
          issued = 0;
        }
      }
      require(cycle_ < 40 * work + 100000, "timeout");
    }
    cycles_ = cycle_;
    require(blocks_ == uint64_t(nstages_) * KC * NC, "block op count");
    require(first_block_.size() == nstages_, "COMPUTE count");
    for (auto w : c_written_) require(w == 1, "C line not written exactly once");
  }

  void check() const {
    std::vector<uint32_t> acc(TILE_M * TILE_N);
    for (uint32_t mt = 0; mt < tiles_m_; ++mt) {
      for (uint32_t nt = 0; nt < tiles_n_; ++nt) {
        for (uint32_t ks = 0; ks < stages_per_tile_; ++ks) {
          for (uint32_t kb = 0; kb < KC; ++kb) {
            const uint32_t k0 = ks * TILE_K + kb * DIM;
            const bool accumulate = ks > 0 || kb > 0;
            for (uint32_t nb = 0; nb < NC; ++nb) {
              for (uint32_t m = 0; m < TILE_M; ++m) {
                const uint16_t* arow = &a_[size_t(mt * TILE_M + m) * o_.k + k0];
                for (uint32_t col = 0; col < DIM; ++col) {
                  const uint32_t n = nt * TILE_N + nb * DIM + col;
                  uint32_t s = 0;
                  for (uint32_t r = 0; r < DIM; ++r) s = cmu_mac(arow[r], b_[size_t(k0 + r) * o_.n + n], s);
                  uint32_t& x = acc[m * TILE_N + nb * DIM + col];
                  x = accumulate ? rv_fadd_s(x, s, 0, nullptr) : s;
                }
              }
            }
          }
        }
        for (uint32_t m = 0; m < TILE_M; ++m) {
          for (uint32_t j = 0; j < TILE_N; ++j) {
            uint32_t got = c_[size_t(mt * TILE_M + m) * o_.n + nt * TILE_N + j];
            if (got != acc[m * TILE_N + j]) {
              throw std::runtime_error("C[" + std::to_string(mt * TILE_M + m) + "][" +
                                       std::to_string(nt * TILE_N + j) + "] differs from the reference");
            }
          }
        }
      }
    }
  }

  void report() const {
    const uint64_t macs = uint64_t(o_.m) * o_.n * o_.k;
    const uint64_t work = uint64_t(nstages_) * KC * NC * TILE_M;
    // Gaps: array time between one COMPUTE's first block op and the next's,
    // beyond the 2048 cycles of block ops, within a tile and across a tile
    // boundary (which includes the STORE).
    uint64_t in_tile = 0, across = 0, n_in = 0, n_across = 0;
    for (size_t i = 1; i < first_block_.size(); ++i) {
      int64_t gap = int64_t(first_block_[i] - first_block_[i - 1]) - int64_t(KC * NC * TILE_M);
      if (i % stages_per_tile_ == 0) { across += gap; ++n_across; }
      else                           { in_tile += gap; ++n_in; }
    }
    const uint64_t start = first_block_.front();
    const uint64_t tail = cycles_ - first_block_.back() - KC * NC * TILE_M;
    std::cout << std::fixed << std::setprecision(1);
    std::cout << "  " << o_.m << "x" << o_.n << "x" << o_.k << ", DXA " << o_.inflight << " reads in flight, "
              << o_.lat << "-cycle reads: " << cycles_ << " cycles, MAC utilization "
              << 100.0 * macs / (double(cycles_) * MACS) << "% (" << MACS << " MACs), array busy "
              << 100.0 * work / cycles_ << "%\n";
    std::cout << "    first block op at cycle " << start << "; mean gap between COMPUTEs "
              << (n_in ? double(in_tile) / n_in : 0.0) << " cycles within a tile, "
              << (n_across ? double(across) / n_across : 0.0) << " across tiles (incl. STORE); last STORE done "
              << tail << " cycles after the last COMPUTE's block ops\n";
    std::cout << "    DXA " << double(dxa_bytes_) / cycles_ << " B/cycle average, held by the ingress "
              << 100.0 * dxa_held_ / cycles_ << "% of cycles\n";
    std::cout << "CSV," << o_.m << ',' << o_.n << ',' << o_.k << ',' << o_.inflight << ',' << o_.lat << ','
              << cycles_ << ',' << std::setprecision(4) << 100.0 * macs / (double(cycles_) * MACS) << ','
              << 100.0 * work / cycles_ << ',' << start << ','
              << (n_in ? double(in_tile) / n_in : 0.0) << ',' << (n_across ? double(across) / n_across : 0.0)
              << ',' << double(dxa_bytes_) / cycles_ << '\n';
  }

private:
  void require(bool cond, const std::string& msg) const {
    if (!cond) throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + msg);
  }

  void reset() {
    dut_.fill_valid = 0;
    dut_.dxa_valid = 0;
    dut_.cmd_valid = 0;
    dut_.completion_ready = 0;
    dut_.acc_rd_valid = 0;
    dut_.mem_req_ready = 0;
    for (int i = 0; i < 2; ++i) {
      dut_.reset = 1;
      dut_.clk = 0;
      dut_.eval();
      if (trace_.is_open()) trace_line();
      dut_.clk = 1;
      dut_.eval();
    }
    dut_.reset = 0;
    cycle_ = 0;
  }

  template <typename T> void put(const T& v) { trace_ << ' ' << std::hex << uint64_t(v); }
  template <std::size_t N> void put(const VlWide<N>& v) {
    trace_ << ' ' << std::hex << std::setfill('0');
    for (std::size_t i = N; i-- > 0;) trace_ << std::setw(8) << v[i];
  }

  void trace_line() {
    auto& d = dut_;
    put(d.reset); put(d.fill_valid); put(d.fill_slot); put(d.fill_m); put(d.dxa_valid); put(d.dxa_addr);
    put(d.dxa_data); put(d.dxa_byteen); put(d.dxa_last); put(d.cmd_valid); put(d.cmd_opcode);
    put(d.cmd_tag); put(d.cmd_slot); put(d.cmd_m); put(d.cmd_acc_addr); put(d.cmd_accumulate);
    put(d.cmd_n_chunks); put(d.cmd_dst_addr); put(d.cmd_dst_stride); put(d.completion_ready);
    put(d.acc_rd_valid); put(d.acc_rd_row); put(d.mem_req_ready);
    put(d.fill_ready); put(d.dxa_ready); put(d.cmd_ready); put(d.slot_landed); put(d.slot_busy);
    put(d.busy); put(d.completion_valid); put(d.completion_tag); put(d.completion_error);
    put(d.mem_req_valid); put(d.mem_req_rw); put(d.mem_req_addr); put(d.mem_req_data);
    put(d.ingress_error); put(d.sequencer_error); put(d.datapath_error); put(d.cwriter_error);
    trace_ << '\n';
  }

  uint32_t lines(uint32_t xfer) const { return (xfer % 2 ? TILE_K : TILE_M) * 2; }

  // Line `line` of transfer `xfer` (stage xfer / 2; A if even, B if odd) is
  // half of one 128-byte row of A or B, i.e. two 16-element chunks.
  void drive_beat(uint32_t xfer, uint32_t line, uint32_t beat) {
    const uint32_t g = xfer / 2, slot = g % 2, t = g / stages_per_tile_, ks = g % stages_per_tile_;
    const uint32_t mt = t / tiles_n_, nt = t % tiles_n_;
    const uint32_t r = line / 2, chunk = (line % 2) * 2 + beat;
    const bool is_b = xfer % 2;
    const uint16_t* src;
    uint32_t addr;
    if (!is_b) {
      src = &a_[size_t(mt * TILE_M + r) * o_.k + ks * TILE_K + chunk * DIM];
      addr = slot * 2 * BANK_ROWS + r * KC + chunk;
    } else {
      src = &b_[size_t(ks * TILE_K + r) * o_.n + nt * TILE_N + chunk * DIM];
      addr = slot * 2 * BANK_ROWS + BANK_ROWS + r * NC + chunk;
    }
    dut_.dxa_addr = addr;
    for (uint32_t w = 0; w < 8; ++w) dut_.dxa_data[w] = uint32_t(src[2 * w]) | (uint32_t(src[2 * w + 1]) << 16);
    dut_.dxa_byteen = 0xffffffffu;
    dut_.dxa_last = line == lines(xfer) - 1 && beat == 1;
  }

  void drive_cmd(const Cmd& c) {
    dut_.cmd_opcode = c.opcode;
    dut_.cmd_tag = c.tag;
    dut_.cmd_slot = c.slot;
    dut_.cmd_m = TILE_M;
    dut_.cmd_acc_addr = 0;
    dut_.cmd_accumulate = c.accumulate;
    dut_.cmd_n_chunks = NC;
    dut_.cmd_dst_addr = c.dst_addr;
    dut_.cmd_dst_stride = c.dst_stride;
  }

  void capture_line() {
    require(dut_.mem_req_rw && dut_.mem_req_byteen == ~0ull, "C write not a full-line write");
    uint64_t addr = uint64_t(dut_.mem_req_addr) * LINE;
    require(addr >= C_BASE && addr < C_BASE + c_.size() * 4, "C write outside C");
    size_t idx = (addr - C_BASE) / 4;
    for (uint32_t i = 0; i < DIM; ++i) c_[idx + i] = dut_.mem_req_data[i];
    ++c_written_[idx / DIM];
  }

  Options o_;
  uint32_t tiles_m_, tiles_n_, stages_per_tile_, nstages_;
  std::vector<uint16_t> a_, b_;
  std::vector<uint32_t> c_;
  std::vector<uint8_t> c_written_;
  std::vector<Cmd> cmds_;
  VVX_cmu_boundary_top dut_;
  std::ofstream trace_;
  uint64_t cycle_ = 0, cycles_ = 0, blocks_ = 0, dxa_bytes_ = 0, dxa_held_ = 0;
  std::vector<uint64_t> first_block_;
};

} // namespace

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  Options o;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto val = [&]() -> uint32_t {
      if (i + 1 >= argc) throw std::invalid_argument(a + " needs a value");
      return uint32_t(std::strtoul(argv[++i], nullptr, 0));
    };
    try {
      if (a == "-m") o.m = val();
      else if (a == "-n") o.n = val();
      else if (a == "-k") o.k = val();
      else if (a == "-w") o.inflight = val();
      else if (a == "-l") o.lat = val();
      else if (a == "-s") o.seed = val();
      else if (a == "--no-check") o.check = false;
      else if (a == "-t") { if (i + 1 >= argc) throw std::invalid_argument("-t needs a file"); o.trace = argv[++i]; }
      else if (a.rfind("+", 0) == 0) continue;   // plusargs are the model's
      else throw std::invalid_argument("unknown option " + a);
    } catch (const std::exception& e) {
      std::cerr << "usage: cmu_gemm [-m M] [-n N] [-k K] [-w reads in flight] [-l read latency] [-s seed] "
                   "[--no-check] [-t port trace file]\n" << e.what() << '\n';
      return 2;
    }
  }
  if (o.m % TILE_M || o.n % TILE_N || o.k % TILE_K || !o.m || !o.n || !o.k || !o.inflight || !o.lat) {
    std::cerr << "FAIL: M, N, K must be multiples of 128, 64, 64; -w and -l at least 1\n";
    return 2;
  }
  try {
    Gemm g(o);
    g.run();
    if (o.check) g.check();
    std::cout << (o.check ? "PASS: CMU GEMM, C equals the reference\n" : "DONE: CMU GEMM (C not checked)\n");
    g.report();
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
