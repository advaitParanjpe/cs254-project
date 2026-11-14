#include "VVX_cmu_operand_ingress_top.h"
#include "cmu_operand_ingress.h"
#include <verilated.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <numeric>
#include <random>
#include <sstream>
#include <stdexcept>
#include <vector>

using namespace vortex;
namespace {
using Inputs = CmuOperandIngressModel::Inputs;
using Outputs = CmuOperandIngressModel::Outputs;

std::string payload(const Outputs& o) {
  std::ostringstream s;
  s << o.fill_ready << ',' << o.dxa_ready << ',' << o.write_valid << ',' << o.acquire_ready
    << ',' << o.slot_landed << ',' << o.slot_busy << ',' << o.protocol_error;
  if (o.write_valid) {
    s << ',' << o.write_addr << ',' << o.write_byteen;
    for (auto word : o.write_data) {
      s << ',' << word;
    }
  }
  return s.str();
}

class Testbench {
public:
  explicit Testbench(const std::string& prefix) : model_({}), memory_(65536, 0xa5), expected_(memory_) {
    if (!prefix.empty()) {
      rtl_trace_.open(prefix + "-rtl.csv");
      model_trace_.open(prefix + "-model.csv");
      require(rtl_trace_.good() && model_trace_.good(), "open traces");
    }
    reset();
  }
  void require(bool ok, const std::string& why) const {
    if (!ok) {
      throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + why);
    }
  }
  struct Edge {
    bool direct = false, fill = false, acquire = false, sw = false, release = false, done = false;
    uint32_t release_tag = 0;
  };
  Edge step(const Inputs& input = {}) {
    dut_.clk = 0;
    dut_.reset = input.reset;
    dut_.fill_valid = input.fill_valid;
    dut_.fill_slot = input.fill_slot;
    dut_.fill_m = input.fill_m;
    dut_.direct_valid = input.dxa_valid;
    dut_.direct_addr = input.dxa_addr;
    for (size_t i = 0; i < 8; ++i) {
      dut_.direct_data[i] = input.dxa_data[i];
    }
    dut_.direct_byteen = input.dxa_byteen;
    dut_.direct_last = input.dxa_last;
    dut_.wr_ready = input.write_ready;
    dut_.acquire_valid = input.acquire_valid;
    dut_.acquire_slot = input.acquire_slot;
    dut_.acquire_m = input.acquire_m;
    dut_.release_valid = input.release_valid;
    dut_.release_slot = input.release_slot;
    dut_.eval();
    Inputs observed = input;
    observed.acquire_valid = dut_.observed_acquire_valid;
    observed.acquire_slot = dut_.observed_acquire_slot;
    observed.acquire_m = dut_.observed_acquire_m;
    observed.release_valid = dut_.observed_release_valid;
    observed.release_slot = dut_.observed_release_slot;
    observed.dxa_valid = dut_.observed_valid;
    observed.dxa_addr = dut_.observed_addr;
    observed.dxa_byteen = dut_.observed_byteen;
    observed.dxa_last = dut_.observed_last;
    for (size_t i = 0; i < 8; ++i) {
      observed.dxa_data[i] = dut_.observed_data[i];
    }
    const auto got = actual(), want = model_.outputs(observed);
    if (!input.reset) {
      require(payload(got) == payload(want), "ingress RTL/model cycle parity\nRTL " + payload(got) + "\nC++ " + payload(want));
      if (held_) {
        require(got.write_valid && got.write_addr == held_write_.write_addr
            && got.write_data == held_write_.write_data && got.write_byteen == held_write_.write_byteen,
            "write payload stable while SRAM stalls");
      }
      if (got.write_valid && input.write_ready) {
        require(got.write_addr < 2048, "SRAM row range");
        require(!(got.slot_busy & (1u << (got.write_addr / 1024))), "no write into a compute-owned slot");
        require(got.write_addr == observed.dxa_addr && got.write_data == observed.dxa_data
            && got.write_byteen == observed.dxa_byteen, "write address/data/mask preserved");
        for (uint32_t b = 0; b < 32; ++b) {
          if ((got.write_byteen >> b) & 1) {
            memory_.at(got.write_addr * 32 + b) = (got.write_data[b / 4] >> (8 * (b % 4))) & 255;
            ++bytes_;
          }
        }
        ++writes_;
      }
      held_ = got.write_valid && !input.write_ready;
      held_write_ = got;
      if (rtl_trace_.is_open()) {
        rtl_trace_ << cycle_ << ',' << payload(got) << '\n';
        model_trace_ << cycle_ << ',' << payload(want) << '\n';
      }
    } else {
      held_ = false;
    }
    Edge edge{bool(dut_.direct_ready && input.dxa_valid), bool(dut_.fill_ready && input.fill_valid),
        bool(dut_.acquire_ready && input.acquire_valid), bool(dut_.sw_valid && dut_.sw_ready),
        bool(dut_.release_en), bool(dut_.transfer_done), uint32_t(dut_.release_tag)};
    model_.tick(observed);
    dut_.clk = 1;
    dut_.eval();
    ++cycle_;
    return edge;
  }
  void reset() {
    dut_.seq_enable = 0;
    dut_.seq_valid = 0;
    dut_.seq_m = 1;
    dut_.seq_slot = 0;
    dut_.seq_block_ready = 0;
    dut_.seq_done_valid = 0;
    dut_.seq_done_tag = 0;
    dut_.writer_mode = 0;
    dut_.writer_bank = 0;
    dut_.transfer_active = 0;
    dut_.transfer_start = 0;
    dut_.sw_valid = 0;
    dut_.sw_tag = 0;
    dut_.sw_byte_addr = 0;
    dut_.sw_byte_offset = 0;
    dut_.sw_length = 64;
    dut_.sw_oob = 0;
    dut_.sw_last = 0;
    dut_.sw_outstanding = 0;
    Inputs in;
    in.reset = true;
    in.dxa_valid = true;
    in.dxa_byteen = 0xffffffff;
    in.write_ready = true;
    step(in);
    step();
    require(dut_.slot_landed == 0 && dut_.slot_busy == 0 && !dut_.protocol_error, "reset clears slot state");
  }
  void begin(uint32_t slot, uint32_t m) {
    Inputs in;
    in.fill_valid = true;
    in.fill_slot = slot;
    in.fill_m = m;
    require(step(in).fill, "begin fill of free slot");
    require(!(dut_.slot_landed & (1u << slot)), "new stage cannot reuse old landed state");
  }
  void acquire(uint32_t slot, uint32_t m) {
    Inputs in;
    in.acquire_valid = true;
    in.acquire_slot = slot;
    in.acquire_m = m;
    require(step(in).acquire, "acquire only a fully landed stage");
    require(dut_.slot_busy & (1u << slot), "acquire locks slot");
  }
  void release(uint32_t slot) {
    Inputs in;
    in.release_valid = true;
    in.release_slot = slot;
    step(in);
    require(!(dut_.slot_landed & (1u << slot)) && !(dut_.slot_busy & (1u << slot)), "release clears ownership and landed");
  }
  static uint8_t pattern(uint32_t byte, uint32_t generation) {
    const uint16_t value = uint16_t((byte / 2) * 37 + generation * 173);
    return value >> ((byte % 2) * 8);
  }
  void manual_operand(uint32_t bank, uint32_t row_count, std::mt19937& rng, bool partial) {
    std::vector<uint32_t> order(row_count);
    std::iota(order.begin(), order.end(), 0);
    std::shuffle(order.begin(), order.end(), rng);
    for (uint32_t i = 0; i < row_count; ++i) {
      const uint32_t row = bank * 512 + order[i];
      for (uint32_t part = 0; part < (partial ? 2u : 1u); ++part) {
        Inputs in;
        in.dxa_valid = true;
        in.dxa_addr = row;
        in.dxa_byteen = partial ? (part ? 0xaaaaaaaa : 0x55555555) : 0xffffffff;
        in.dxa_last = i + 1 == row_count && (!partial || part == 1);
        for (uint32_t b = 0; b < 32; ++b) {
          const auto value = pattern(row * 32 + b, generation_);
          in.dxa_data[b / 4] |= uint32_t(value) << (8 * (b % 4));
          if ((in.dxa_byteen >> b) & 1) {
            expected_.at(row * 32 + b) = value;
          }
        }
        bool accepted = false;
        for (uint32_t wait = 0; wait < 100; ++wait) {
          in.write_ready = rng() % 4;
          accepted = step(in).direct;
          if (accepted) {
            break;
          }
        }
        require(accepted, "bounded write stalls");
        require(!dut_.protocol_error, "valid row-major writes accepted");
      }
    }
    ++generation_;
    require(memory_ == expected_, "all enabled bytes correct and other SRAM bytes untouched");
  }
  void writer_operand(uint32_t bank, uint32_t row_count, std::mt19937& rng) {
    dut_.writer_mode = 1;
    dut_.writer_bank = bank;
    dut_.transfer_active = 1;
    dut_.transfer_start = 1;
    dut_.sw_valid = 0;
    step();
    dut_.transfer_start = 0;
    const uint32_t count = row_count / 2;
    uint32_t done_count = 0;
    for (uint32_t first = 0; first < count; first += 8) {
      const uint32_t length = std::min(8u, count - first);
      std::vector<uint32_t> order(length);
      std::iota(order.begin(), order.end(), 0);
      std::reverse(order.begin(), order.end());
      uint32_t remaining = length, next = 0;
      std::array<bool, 8> released{};
      for (uint32_t watchdog = 0; remaining && watchdog < 5000; ++watchdog) {
        dut_.sw_outstanding = remaining;
        dut_.sw_valid = next < length;
        if (next < length) {
          const uint32_t local = order[next], cl = first + local;
          dut_.sw_tag = local;
          dut_.sw_byte_addr = cl * 64;
          dut_.sw_byte_offset = 0;
          dut_.sw_length = 64;
          dut_.sw_oob = cl % 13 == 0;
          dut_.sw_last = cl + 1 == count;
          for (uint32_t w = 0; w < 16; ++w) {
            uint32_t word = 0;
            for (uint32_t b = 0; b < 4; ++b) {
              const uint32_t addr = bank * 16384 + cl * 64 + w * 4 + b;
              const uint8_t value = dut_.sw_oob ? 0 : pattern(addr, generation_);
              word |= uint32_t(value) << (8 * b);
              expected_.at(addr) = value;
            }
            dut_.sw_data[w] = word;
          }
        }
        Inputs in;
        in.write_ready = rng() % 3;
        const auto edge = step(in);
        if (edge.sw) {
          if (dut_.sw_last && remaining > 1) {
            ++early_last_;
          }
          ++next;
        }
        if (edge.release) {
          require(edge.release_tag < length && !released[edge.release_tag], "DXA releases each cache-line tag once");
          released[edge.release_tag] = true;
          --remaining;
        }
        if (edge.done) {
          require(first + length == count && remaining == 0, "DXA completion after every SRAM beat is accepted");
          ++done_count;
        }
      }
      require(remaining == 0 && next == length, "DXA writer drains out-of-order cache lines");
    }
    dut_.sw_valid = 0;
    dut_.transfer_active = 0;
    step();
    dut_.writer_mode = 0;
    ++generation_;
    require(done_count == 1, "one final DXA notification per operand");
    require(!dut_.protocol_error && memory_ == expected_, "real DXA writer data/zero-fill and bank placement");
  }
  void tests() {
    std::mt19937 rng(254);
    begin(0, 128);
    writer_operand(0, 512, rng);
    require(dut_.slot_landed == 0, "A alone is insufficient");
    writer_operand(1, 256, rng);
    require(dut_.slot_landed == 1, "A and B both landed");
    acquire(0, 128);
    Inputs blocked;
    blocked.dxa_valid = true;
    blocked.dxa_addr = 0;
    blocked.dxa_byteen = 0xffffffff;
    blocked.write_ready = true;
    for (uint32_t i = 0; i < 20; ++i) {
      require(!step(blocked).direct && !dut_.wr_valid, "busy slot blocks overwrite even when SRAM ready");
    }
    begin(1, 7);
    writer_operand(2, 28, rng);
    writer_operand(3, 256, rng);
    require(dut_.slot_busy == 1 && dut_.slot_landed == 3, "DXA fills alternate slot during compute");
    acquire(1, 1);
    release(0);
    release(1);

    for (uint32_t seed : {1u, 254u, 0xc0ffeeu}) {
      rng.seed(seed);
      for (uint32_t run = 0; run < 12; ++run) {
        const uint32_t slot = run % 2, m = 1 + rng() % 128;
        begin(slot, m);
        // Alternating byte masks verify partial writes without altering other bytes.
        manual_operand(slot * 2 + 1, 256, rng, run % 3 == 0);
        require(!(dut_.slot_landed & (1u << slot)), "B alone is insufficient");
        manual_operand(slot * 2, m * 4, rng, run % 3 == 0);
        acquire(slot, m);
        release(slot);
      }
    }
    reset();
    dut_.seq_enable = 1;
    dut_.seq_valid = 1;
    dut_.seq_m = 7;
    step();
    dut_.seq_valid = 0;
    begin(0, 7);
    writer_operand(0, 28, rng);
    require(!dut_.seq_block_valid, "connected sequencer waits for B");
    writer_operand(1, 256, rng);
    for (uint32_t i = 0; i < 3; ++i) {
      step();
    }
    require(dut_.slot_busy == 1 && dut_.seq_block_valid, "landed handshake starts connected sequencer");
    begin(1, 1);
    writer_operand(2, 4, rng);
    writer_operand(3, 256, rng);
    require(dut_.slot_busy == 1 && dut_.slot_landed == 3, "connected compute overlaps alternate-slot DXA");
    std::vector<uint32_t> tags;
    dut_.seq_block_ready = 1;
    for (uint32_t index = 0; index < 16; ++index) {
      require(dut_.seq_block_valid, "connected sequencer feeds all 16 blocks without done");
      require(dut_.seq_a_addr == index / 4 && dut_.seq_b_addr == 512 + (index / 4) * 64 + index % 4
          && dut_.seq_acc_addr == index % 4 && dut_.seq_accumulate == (index >= 4), "connected block addresses and K accumulation");
      tags.push_back(dut_.seq_block_tag);
      step();
    }
    dut_.seq_block_ready = 0;
    for (uint32_t i = 0; i < 100; ++i) {
      step();
      require(dut_.slot_busy == 1 && !dut_.seq_completion_valid, "slot stays protected after issue until actual done");
    }
    dut_.seq_done_valid = 1;
    for (auto it = tags.rbegin(); it != tags.rend(); ++it) {
      dut_.seq_done_tag = *it;
      step();
    }
    dut_.seq_done_valid = 0;
    step();
    require(dut_.seq_completion_valid && dut_.slot_busy == 0 && dut_.slot_landed == 2,
        "all tagged completions release only the consumed slot");
    require(!dut_.seq_protocol_error && !dut_.protocol_error, "connected control has no protocol errors");
    step();
    dut_.seq_enable = 0;

    for (uint32_t variant = 0; variant < 7; ++variant) {
      reset();
      begin(0, 1);
      Inputs bad;
      bad.dxa_valid = true;
      bad.dxa_byteen = 0xffffffff;
      bad.write_ready = true;
      switch (variant) {
      case 0: bad.dxa_addr = 2048; break;
      case 1: bad.dxa_addr = 4; break;
      case 2: bad.dxa_byteen = 0; break;
      case 3: bad.dxa_last = true; break;
      case 4:
        for (uint32_t row = 0; row < 3; ++row) {
          Inputs good = bad;
          good.dxa_addr = row;
          step(good);
        }
        bad.dxa_addr = 3;
        break;
      case 5:
        bad.dxa_valid = false;
        bad.release_valid = true;
        break;
      case 6:
        bad.dxa_valid = false;
        bad.fill_valid = true;
        bad.fill_slot = true;
        bad.fill_m = 129;
        break;
      }
      const auto old_memory = memory_;
      step(bad);
      require(dut_.protocol_error && !dut_.slot_landed, "invalid write/ownership protocol detected");
      require(memory_ == old_memory, "malformed beat cannot write SRAM");
      expected_ = memory_;
    }
    reset();
    begin(0, 1);
    Inputs stalled;
    stalled.dxa_valid = true;
    stalled.dxa_byteen = 0xffffffff;
    step(stalled);
    reset();
    require(!dut_.slot_landed && !dut_.slot_busy, "reset aborts stalled transfer");
    require(early_last_ >= 4, "actual DXA deferred-last path exercised in every bank");
    std::cout << "PASS: CMU operand boundary, " << cycle_ << " cycles, " << writes_ << " SRAM writes, "
              << bytes_ << " enabled bytes, " << early_last_ << " early-last DXA responses\n";
  }
private:
  Outputs actual() const {
    Outputs out;
    out.fill_ready = dut_.fill_ready;
    out.dxa_ready = dut_.observed_ready;
    out.write_valid = dut_.wr_valid;
    out.write_addr = dut_.wr_addr;
    for (uint32_t i = 0; i < 8; ++i) {
      out.write_data[i] = dut_.wr_data[i];
    }
    out.write_byteen = dut_.wr_byteen;
    out.acquire_ready = dut_.acquire_ready;
    out.slot_landed = dut_.slot_landed;
    out.slot_busy = dut_.slot_busy;
    out.protocol_error = dut_.protocol_error;
    return out;
  }
  VVX_cmu_operand_ingress_top dut_;
  CmuOperandIngressModel model_;
  std::vector<uint8_t> memory_, expected_;
  uint64_t cycle_ = 0, writes_ = 0, bytes_ = 0;
  uint32_t generation_ = 1, early_last_ = 0;
  bool held_ = false;
  Outputs held_write_;
  std::ofstream rtl_trace_, model_trace_;
};
}
int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    Testbench tb(argc > 1 ? argv[1] : "");
    tb.tests();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
