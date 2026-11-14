#include "VVX_cmu_sequencer.h"
#include "cmu_sequencer.h"
#include <verilated.h>
#include <algorithm>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vortex;
namespace {
using Inputs = CmuSequencerModel::Inputs;
using Outputs = CmuSequencerModel::Outputs;
const CmuSequenceConfig config{CMU_TEST_QUEUE_DEPTH, CMU_TEST_TILE_M, CMU_TEST_TILE_N,
    CMU_TEST_TILE_K, CMU_TEST_SPAD_SIZE, CMU_TEST_ACC_SIZE};
const uint32_t blocks = config.tile_k / 16 * (config.tile_n / 16);

std::string payload(const Outputs& o) {
  std::ostringstream s;
  s << o.command_ready << ',' << o.busy << ',' << o.protocol_error << ','
    << o.slot_acquire_valid << ',' << o.slot_release_valid << ',' << o.block_valid << ','
    << o.store_valid << ',' << o.completion_valid;
  if (o.slot_acquire_valid) {
    s << ",A," << o.slot_acquire_id << ',' << o.slot_acquire_m;
  }
  if (o.slot_release_valid) {
    s << ",R," << o.slot_release_id;
  }
  if (o.block_valid) {
    const auto& b = o.block;
    s << ",B," << b.a_addr << ',' << b.a_stride << ',' << b.b_addr << ',' << b.b_stride
      << ',' << b.acc_addr << ',' << b.acc_stride << ',' << b.m << ',' << b.accumulate << ',' << b.tag;
  }
  if (o.store_valid) {
    const auto& b = o.store;
    s << ",S," << b.acc_addr << ',' << b.acc_stride << ',' << b.m << ',' << b.n_chunks
      << ',' << b.dst_addr << ',' << b.dst_stride << ',' << b.tag;
  }
  if (o.completion_valid) {
    s << ",C," << o.completion_core << ',' << o.completion_tag << ',' << o.completion_error;
  }
  return s.str();
}

class Testbench {
public:
  explicit Testbench(const std::string& prefix) : model_(config) {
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
  Outputs output() const { return model_.outputs(); }
  void reset() {
    Inputs in;
    in.reset = true;
    in.command_valid = true;
    in.block_done_valid = true;
    in.store_done_valid = true;
    step(in);
    require(!output().busy && !output().protocol_error && output().command_ready, "reset flushes all state");
  }
  CmuWork work(uint32_t opcode = VX_CMU_OP_COMPUTE, uint32_t m = 1, uint32_t slot = 0) {
    CmuWork c;
    c.opcode = opcode;
    c.m = m;
    c.slot = slot;
    c.tag = ++tag_;
    c.core = tag_ % 4;
    c.n_chunks = config.tile_n / 16;
    c.dst_stride = config.tile_n * 4 + 64;
    c.dst_addr = 0x100000040ull;
    return c;
  }
  void step(const Inputs& in = {}, uint32_t expected_error = 0) {
    dut_.clk = 0;
    dut_.reset = in.reset;
    dut_.cmd_valid = in.command_valid;
    dut_.cmd_opcode = in.command.opcode;
    dut_.cmd_core = in.command.core;
    dut_.cmd_tag = in.command.tag;
    dut_.cmd_slot = in.command.slot;
    dut_.cmd_m = in.command.m;
    dut_.cmd_acc_addr = in.command.acc_addr;
    dut_.cmd_accumulate = in.command.accumulate;
    dut_.cmd_n_chunks = in.command.n_chunks;
    dut_.cmd_dst_addr = in.command.dst_addr;
    dut_.cmd_dst_stride = in.command.dst_stride;
    dut_.slot_acquire_ready = in.slot_acquire_ready;
    dut_.block_ready = in.block_ready;
    dut_.block_done_valid = in.block_done_valid;
    dut_.block_done_tag = in.block_done_tag;
    dut_.store_ready = in.store_ready;
    dut_.store_done_valid = in.store_done_valid;
    dut_.store_done_tag = in.store_done_tag;
    dut_.completion_ready = in.completion_ready;
    dut_.eval();
    const auto before = actual();
    if (in.reset) {
      aborted_ += expected_.size();
      expected_.clear();
      pending_.clear();
      store_pending_ = false;
      next_issue_ = 0;
      fault_ = false;
    } else {
      if (before.slot_acquire_valid && in.slot_acquire_ready) {
        auto& e = front();
        require(!e.error && !e.acquired && e.work.opcode == VX_CMU_OP_COMPUTE, "valid slot claim");
        require(before.slot_acquire_id == e.work.slot && before.slot_acquire_m == e.work.m, "slot identity/shape");
        e.acquired = true;
      }
      if (before.slot_release_valid) {
        auto& e = front();
        require(e.acquired && e.completed == blocks && !e.released, "release after all tagged block completions");
        require(before.slot_release_id == e.work.slot, "release same slot");
        e.released = true;
      }
      if (in.block_done_valid) {
        const auto it = pending_.find(in.block_done_tag);
        if (it != pending_.end()) {
          ++front().completed;
          pending_.erase(it);
        } else {
          fault_ = true;
        }
      }
      if (in.store_done_valid) {
        if (store_pending_ && in.store_done_tag == store_tag_) {
          front().stored = true;
          store_pending_ = false;
        } else {
          fault_ = true;
        }
      }
      if (before.block_valid && in.block_ready) {
        auto& e = front();
        const auto& b = before.block;
        const auto& c = e.work;
        const uint32_t nc = config.tile_n / 16, kc = config.tile_k / 16;
        const uint32_t n = e.issued % nc, k = e.issued / nc;
        const uint32_t slot_bytes = c.slot * config.spad_size / 2;
        require(!e.error && e.acquired && !e.released && e.issued < blocks, "issue only valid acquired compute");
        require(b.a_addr * 32 == slot_bytes + k * 32 && b.a_stride == kc, "A row-major chunk/stride");
        require(b.b_addr * 32 == slot_bytes + config.spad_size / 4 + (k * 16 * config.tile_n + n * 16) * 2
            && b.b_stride == nc, "B row-major chunk/stride");
        require(b.acc_addr == c.acc_addr + n && b.acc_stride == nc && b.m == c.m, "accumulator rows/stride");
        require(b.accumulate == (c.accumulate || k != 0), "first K overwrites, later K accumulates");
        require(pending_.count(b.tag) == 0, "unique live block tag");
        require((b.tag & 255) == e.issued, "block tag index");
        pending_[b.tag] = cycle_ + 200 + (e.issued * 37) % 127;
        next_issue_ = cycle_ + std::max(c.m, 16u);
        ++e.issued;
        ++issued_;
        peak_pending_ = std::max(peak_pending_, pending_.size());
      }
      if (before.store_valid && in.store_ready) {
        auto& e = front();
        const auto& c = e.work;
        const auto& s = before.store;
        require(c.opcode == VX_CMU_OP_STORE && !e.error && !e.store_issued && pending_.empty(), "store ordered after prior compute");
        require(s.acc_addr == c.acc_addr && s.acc_stride == config.tile_n / 16 && s.m == c.m
            && s.n_chunks == c.n_chunks && s.dst_addr == c.dst_addr && s.dst_stride == c.dst_stride, "store descriptor exact");
        e.store_issued = true;
        store_pending_ = true;
        store_tag_ = s.tag;
        store_due_ = cycle_ + 79;
      }
      if (before.completion_valid && in.completion_ready) {
        auto& e = front();
        require(before.completion_tag == e.work.tag && before.completion_core == e.work.core
            && before.completion_error == e.error, "completion owner/tag/error in FIFO order");
        require(e.error || (e.work.opcode == VX_CMU_OP_STORE ? e.stored : e.completed == blocks && e.released),
            "completion means backend finished, not dispatched");
        expected_.pop_front();
        ++completed_;
      }
      if (in.command_valid && before.command_ready) {
        expected_.push_back({in.command, expected_error});
        ++accepted_;
      }
    }
    dut_.clk = 1;
    dut_.eval();
    model_.tick(in);
    ++cycle_;
    const auto got = actual(), want = output();
    require(payload(got) == payload(want), "RTL/model parity\nRTL " + payload(got) + "\nC++ " + payload(want));
    require(got.protocol_error == fault_, "unexpected/duplicate completions detected");
    if (!in.reset && before.block_valid && !in.block_ready) {
      require(got.block_valid && same_block(before.block, got.block), "block stable under backpressure");
    }
    if (!in.reset && before.store_valid && !in.store_ready) {
      require(got.store_valid && same_store(before.store, got.store), "store stable under backpressure");
    }
    if (!in.reset && before.completion_valid && !in.completion_ready) {
      require(got.completion_valid && before.completion_tag == got.completion_tag
          && before.completion_core == got.completion_core && before.completion_error == got.completion_error,
          "completion stable under backpressure");
    }
    if (rtl_trace_.is_open()) {
      rtl_trace_ << cycle_ << ',' << payload(got) << '\n';
      model_trace_ << cycle_ << ',' << payload(want) << '\n';
    }
  }
  void submit(const CmuWork& c, uint32_t error = 0) {
    require(output().command_ready, "queue space for directed submission");
    Inputs in;
    in.command_valid = true;
    in.command = c;
    step(in, error);
  }
  Inputs backend(bool throttle = false) const {
    Inputs in;
    in.slot_acquire_ready = true;
    in.block_ready = !throttle || cycle_ >= next_issue_;
    in.store_ready = true;
    in.completion_ready = true;
    // Returning a later tag first checks completion bookkeeping, not just counts.
    for (auto it = pending_.rbegin(); it != pending_.rend(); ++it) {
      if (cycle_ >= it->second) {
        in.block_done_valid = true;
        in.block_done_tag = it->first;
        break;
      }
    }
    in.store_done_valid = store_pending_ && cycle_ >= store_due_;
    in.store_done_tag = store_tag_;
    return in;
  }
  void drain() {
    for (uint32_t i = 0; output().busy && i < 100000; ++i) {
      step(backend());
    }
    require(!output().busy && expected_.empty() && pending_.empty() && !store_pending_, "bounded drain");
    require(accepted_ == completed_ + aborted_, "every accepted command completed or reset-aborted");
  }
  void directed() {
    auto c = work(VX_CMU_OP_COMPUTE, config.tile_m, 1);
    submit(c);
    submit(work(VX_CMU_OP_STORE, config.tile_m));
    for (uint32_t i = 0; i < 20; ++i) {
      step();
      require(!output().block_valid && !output().store_valid && !output().completion_valid, "wait for landed slot");
    }
    auto in = backend();
    step(in);
    for (uint32_t i = 0; i < blocks; ++i) {
      step(backend());
    }
    require(pending_.size() == blocks && !output().completion_valid && !output().store_valid,
        "all block ops issued without waiting for done; store still blocked");
    for (uint32_t i = 0; i < 10; ++i) {
      step();
      require(!output().completion_valid && !output().store_valid, "no guessed completion latency");
    }
    drain();
    for (uint32_t m : {1u, std::min(7u, config.tile_m), std::min(16u, config.tile_m), config.tile_m}) {
      c = work(VX_CMU_OP_COMPUTE, m, m % 2);
      c.accumulate = true;
      submit(c);
      drain();
    }
    c = work(VX_CMU_OP_COMPUTE, 1);
    c.acc_addr = config.acc_size / 64 - config.tile_n / 16;
    submit(c);
    drain();
    for (uint32_t variant = 0; variant < 12; ++variant) {
      c = work(variant >= 5 ? VX_CMU_OP_STORE : VX_CMU_OP_COMPUTE);
      switch (variant) {
      case 0: c.opcode = VX_CMU_OP_LOAD; break;
      case 1: c.slot = 2; break;
      case 2: c.m = 0; break;
      case 3: c.m = config.tile_m + 1; break;
      case 4: c.acc_addr = 0xffffffff; break;
      case 5: c.n_chunks = 0; break;
      case 6: c.n_chunks = config.tile_n / 16 + 1; break;
      case 7: c.dst_addr = 1; break;
      case 8: c.dst_stride = 65; break;
      case 9: c.dst_stride = 0; break;
      case 10: c.dst_addr = 0xffffffffffffffc0ull; c.m = 2; break;
      case 11: c.acc_addr = config.acc_size / 64; break;
      }
      submit(c, variant ? 4 : 2);
      drain();
    }
    c = work(VX_CMU_OP_STORE, 1);
    c.n_chunks = 1;
    c.acc_addr = config.acc_size / 64 - 1;
    c.dst_addr = 0xffffffffffffffc0ull;
    submit(c);
    drain();

    submit(work());
    step();
    for (uint32_t i = 0; i < config.queue_depth; ++i) {
      submit(work());
    }
    require(!output().command_ready, "queue full behind unlanded operands");
    in = {};
    in.command_valid = true;
    in.command = work();
    for (uint32_t i = 0; i < 20; ++i) {
      step(in);
      require(!output().command_ready, "full queue applies backpressure");
    }
    reset();

    submit(work());
    step();
    in = {};
    in.slot_acquire_ready = true;
    step(in);
    in.block_ready = true;
    step(in);
    const auto valid_tag = pending_.begin()->first;
    in = {};
    in.block_done_valid = true;
    in.block_done_tag = valid_tag ^ 0x10000;
    step(in);
    require(output().protocol_error && !output().completion_valid, "wrong generation cannot complete work");
    in.block_done_tag = valid_tag;
    step(in);
    step(in);
    require(output().protocol_error, "duplicate completion detected");
    drain();
    reset();
    for (uint32_t phase = 0; phase < 4; ++phase) {
      submit(work(phase >= 2 ? VX_CMU_OP_STORE : VX_CMU_OP_COMPUTE));
      step();
      if (phase == 1) {
        step(backend());
        step(backend());
      } else if (phase == 3) {
        step(backend());
      }
      reset();
      drain();
    }
  }
  void random(uint32_t seed) {
    std::mt19937 rng(seed);
    bool valid = false;
    CmuWork c;
    uint32_t error = 0;
    for (uint32_t i = 0; i < 30000; ++i) {
      if (!valid && rng() % 3) {
        c = work(rng() % 3 ? VX_CMU_OP_COMPUTE : VX_CMU_OP_STORE,
            1 + rng() % config.tile_m, rng() % 2);
        c.accumulate = rng() % 2;
        error = 0;
        if (rng() % 8 == 0) {
          c.m = 0;
          error = 4;
        }
        valid = true;
      }
      auto in = backend(true);
      in.command_valid = valid;
      in.command = c;
      in.slot_acquire_ready = rng() % 3;
      in.block_ready = in.block_ready && rng() % 4;
      in.store_ready = rng() % 3;
      in.completion_ready = rng() % 3;
      in.reset = rng() % 3001 == 0;
      const bool accepted = valid && output().command_ready;
      step(in, error);
      if (in.reset || accepted) {
        valid = false;
      }
    }
    if (valid) {
      for (uint32_t i = 0; i < 100000; ++i) {
        auto in = backend();
        in.command_valid = true;
        in.command = c;
        const bool take = output().command_ready;
        step(in, error);
        if (take) {
          valid = false;
          break;
        }
      }
      require(!valid, "held producer eventually accepted");
    }
    drain();
  }
  void report() const {
    require(peak_pending_ >= blocks, "tested whole-command overlap");
    std::cout << "PASS: CMU block sequencer queue=" << config.queue_depth << " tile=" << config.tile_m
              << 'x' << config.tile_n << 'x' << config.tile_k << ", " << cycle_ << " cycles, "
              << accepted_ << " commands, " << issued_ << " block ops, " << completed_
              << " completed, " << aborted_ << " reset-aborted\n";
  }
private:
  struct Expected {
    CmuWork work;
    uint32_t error;
    uint32_t issued = 0, completed = 0;
    bool acquired = false, released = false, store_issued = false, stored = false;
  };
  Expected& front() {
    require(!expected_.empty(), "no unsolicited backend action");
    return expected_.front();
  }
  static bool same_block(const CmuBlock& a, const CmuBlock& b) {
    Outputs x, y;
    x.block_valid = y.block_valid = true;
    x.block = a; y.block = b;
    return payload(x) == payload(y);
  }
  static bool same_store(const CmuStore& a, const CmuStore& b) {
    Outputs x, y;
    x.store_valid = y.store_valid = true;
    x.store = a; y.store = b;
    return payload(x) == payload(y);
  }
  Outputs actual() const {
    Outputs o;
    o.command_ready = dut_.cmd_ready;
    o.busy = dut_.busy;
    o.protocol_error = dut_.protocol_error;
    o.slot_acquire_valid = dut_.slot_acquire_valid;
    o.slot_acquire_id = dut_.slot_acquire_id;
    o.slot_acquire_m = dut_.slot_acquire_m;
    o.slot_release_valid = dut_.slot_release_valid;
    o.slot_release_id = dut_.slot_release_id;
    o.block_valid = dut_.block_valid;
    o.block = {dut_.block_a_addr, dut_.block_a_stride, dut_.block_b_addr, dut_.block_b_stride,
        dut_.block_acc_addr, dut_.block_acc_stride, dut_.block_m, dut_.block_tag, bool(dut_.block_accumulate)};
    o.store_valid = dut_.store_valid;
    o.store = {dut_.store_acc_addr, dut_.store_acc_stride, dut_.store_m, dut_.store_n_chunks,
        dut_.store_dst_addr, dut_.store_dst_stride, dut_.store_tag};
    o.completion_valid = dut_.completion_valid;
    o.completion_core = dut_.completion_core;
    o.completion_tag = dut_.completion_tag;
    o.completion_error = dut_.completion_error;
    return o;
  }
  VVX_cmu_sequencer dut_;
  CmuSequencerModel model_;
  std::deque<Expected> expected_;
  std::map<uint32_t, uint64_t> pending_;
  uint64_t cycle_ = 0, next_issue_ = 0, store_due_ = 0;
  uint64_t accepted_ = 0, issued_ = 0, completed_ = 0, aborted_ = 0;
  size_t peak_pending_ = 0;
  uint32_t tag_ = 0, store_tag_ = 0;
  bool store_pending_ = false, fault_ = false;
  std::ofstream rtl_trace_, model_trace_;
};
}

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    Testbench tb(argc > 1 ? argv[1] : "");
    tb.directed();
    for (uint32_t seed : {1u, 254u, 0xc0ffeeu}) {
      tb.random(seed);
    }
    tb.report();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
