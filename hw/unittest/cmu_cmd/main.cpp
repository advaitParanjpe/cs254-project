#include "VVX_cmu_cmd.h"
#include "cmu_command.h"
#include <verilated.h>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

using namespace vortex;

namespace {

class Testbench {
public:
  explicit Testbench(const std::string& trace_prefix)
      : model_(CMU_TEST_CLIENTS) {
    if (!trace_prefix.empty()) {
      rtl_trace_.open(trace_prefix + "-rtl.csv");
      model_trace_.open(trace_prefix + "-model.csv");
      require(rtl_trace_.good() && model_trace_.good(), "open traces");
      for (auto* file : {&rtl_trace_, &model_trace_}) {
        *file << "cycle,request_ready,response_valid,response_id,response_data,response_error,"
                 "command_valid,core,opcode,completion_ready,busy";
        for (uint32_t i = 0; i < VX_CMU_DESC_WORDS; ++i) {
          *file << ",word" << i;
        }
        *file << '\n';
      }
    }
    reset();
  }

  void require(bool condition, const std::string& message) const {
    if (!condition) {
      throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + message);
    }
  }

  CmuCommandModel::Outputs output() const { return model_.outputs(); }
  bool ready(const CmuCommandModel::Inputs& in) const { return model_.outputs(in).request_ready; }

  void reset() {
    CmuCommandModel::Inputs in;
    in.reset = true;
    step(in);
  }

  void step(const CmuCommandModel::Inputs& in = {}) {
    dut_.clk = 0;
    dut_.reset = in.reset;
    dut_.req_valid = in.request_valid;
    dut_.req_core = in.request.core;
    dut_.req_id = in.request.id;
    dut_.req_addr = in.request.address;
    dut_.req_write = in.request.write;
    dut_.req_data = in.request.data;
    dut_.req_byteen = in.request.byte_enable;
    dut_.rsp_ready = in.response_ready;
    dut_.cmd_ready = in.command_ready;
    dut_.done_valid = in.completion_valid;
    dut_.done_error = in.completion_error;
    dut_.slot_status = in.slot_status;
    dut_.protocol_error = in.protocol_error;
    dut_.prefetch_ready = in.prefetch_ready;
    dut_.eval();
    dut_.clk = 1;
    dut_.eval();
    model_.tick(in);
    ++cycle_;
    auto expected = model_.outputs(in);
    auto actual = rtl_output();
    trace(model_trace_, expected);
    trace(rtl_trace_, actual);
    require(actual.request_ready == expected.request_ready, "request readiness parity");
    require(actual.response_valid == expected.response_valid, "response validity parity");
    require(actual.command_valid == expected.command_valid, "command validity parity");
    require(actual.completion_ready == expected.completion_ready, "completion readiness parity");
    require(actual.busy == expected.busy, "busy parity");
    require(bool(dut_.prefetch_valid) == expected.prefetch_valid, "prefetch validity parity");
    require(bool(dut_.prefetch_slot) == expected.prefetch_slot, "prefetch slot parity");
    require(dut_.prefetch_m == expected.prefetch_m, "prefetch rows parity");
    require(actual.response.id == expected.response.id, "response routing parity");
    require(actual.response.data == expected.response.data, "response data parity");
    require(actual.response.error == expected.response.error, "response error parity");
    require(actual.command.core == expected.command.core, "command owner parity");
    require(actual.command.opcode == expected.command.opcode, "command opcode parity");
    require(actual.command.words == expected.command.words, "descriptor parity");
  }

  CmuMmioResponse transact(uint32_t core, uint16_t address, bool write = false,
                           uint32_t data = 0, uint8_t byte_enable = 0xf) {
    require(output().request_ready, "transaction starts with an empty response slot");
    CmuCommandModel::Inputs in;
    in.request_valid = true;
    in.request = {core, ++request_id_, address, write, data, byte_enable};
    step(in);
    require(output().response_valid, "response appears after one edge");
    auto response = output().response;
    require(response.id == request_id_, "request ID echoed");
    in = {};
    in.response_ready = true;
    step(in);
    return response;
  }

  void write(uint32_t core, uint16_t address, uint32_t data,
             uint32_t error = VX_CMU_OK, uint8_t byte_enable = 0xf) {
    require(transact(core, address, true, data, byte_enable).error == error,
            "write error code at " + std::to_string(address));
  }

  uint32_t read(uint32_t core, uint16_t address, uint32_t error = VX_CMU_OK) {
    auto response = transact(core, address);
    require(response.error == error, "read error code at " + std::to_string(address));
    return response.data;
  }

  void dispatch_and_complete(uint32_t error = 0) {
    require(output().command_valid && output().busy, "pending command");
    CmuCommandModel::Inputs in;
    in.command_ready = true;
    // A completion cannot retire an operation on its dispatch edge.
    in.completion_valid = true;
    in.completion_error = 0xdeadbeef;
    step(in);
    require(!output().command_valid && output().completion_ready && output().busy,
            "dispatch precedes completion");
    in = {};
    in.completion_valid = true;
    in.completion_error = error;
    step(in);
    require(!output().busy && !output().completion_ready, "completion retires once");
    step(in);
  }

  uint64_t cycles() const { return cycle_; }

private:
  CmuCommandModel::Outputs rtl_output() const {
    CmuCommandModel::Outputs out;
    out.request_ready = dut_.req_ready;
    out.response_valid = dut_.rsp_valid;
    out.response = {dut_.rsp_id, dut_.rsp_data, dut_.rsp_error};
    out.command_valid = dut_.cmd_valid;
    out.command.core = dut_.cmd_core;
    out.command.opcode = dut_.cmd_opcode;
    for (uint32_t i = 0; i < VX_CMU_DESC_WORDS; ++i) {
      out.command.words[i] = dut_.cmd_words[i];
    }
    out.completion_ready = dut_.done_ready;
    out.busy = dut_.busy;
    return out;
  }

  void trace(std::ofstream& file, const CmuCommandModel::Outputs& out) {
    if (!file.is_open()) {
      return;
    }
    file << cycle_ << ',' << out.request_ready << ',' << out.response_valid << ','
         << out.response.id << ',' << out.response.data << ',' << out.response.error << ','
         << out.command_valid << ',' << out.command.core << ',' << out.command.opcode << ','
         << out.completion_ready << ',' << out.busy;
    for (auto word : out.command.words) {
      file << ',' << word;
    }
    file << '\n';
  }

  VVX_cmu_cmd dut_;
  CmuCommandModel model_;
  uint64_t cycle_ = 0;
  uint32_t request_id_ = 0;
  std::ofstream rtl_trace_;
  std::ofstream model_trace_;
};

void prefetch(Testbench& tb) {
  tb.reset();
  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_COMPUTE);
  CmuCommandModel::Inputs in;
  in.command_ready = true;
  tb.step(in);
  tb.require(tb.output().completion_ready, "compute active during prefetch");
  in = {};
  in.request_valid = true;
  in.request = {0, 77, VX_CMU_REG_PREFETCH, true, (1u << 16) | 33u, 0xf};
#if VX_CFG_CMU_PREFETCH_ENABLED
  for (unsigned i = 0; i < 8; ++i) {
    tb.require(!tb.ready(in), "occupied slot backpressure");
    tb.step(in);
  }
  in.prefetch_ready = true;
  tb.require(tb.ready(in), "free slot accepts reservation");
  tb.step(in);
  tb.require(tb.output().response_valid && !tb.output().response.error, "prefetch acknowledged");
#else
  tb.require(tb.ready(in), "disabled prefetch rejects without blocking");
  tb.step(in);
  tb.require(tb.output().response.error == VX_CMU_ERR_ARGUMENT, "disabled prefetch error");
#endif
  in = {};
  in.response_ready = true;
  tb.step(in);
  tb.require(tb.read(0, VX_CMU_REG_DONE_COUNT) == 0, "prefetch does not retire compute");
  tb.require(tb.read(0, VX_CMU_REG_SUBMIT_COUNT) == 1, "prefetch does not submit command");
  in = {};
  in.completion_valid = true;
  tb.step(in);
  tb.require(tb.read(0, VX_CMU_REG_DONE_COUNT) == 1, "compute retires independently");
  tb.reset();
  for (uint32_t invalid : {0u, 129u, (2u << 16) | 1u, 0x80000001u}) {
    tb.write(0, VX_CMU_REG_PREFETCH, invalid, VX_CMU_ERR_ARGUMENT);
  }
  tb.write(0, VX_CMU_REG_PREFETCH, 1, VX_CMU_ERR_ACCESS, 0x3);
  tb.reset();
}

void blocking_wait(Testbench& tb) {
  tb.reset();
  tb.write(0, VX_CMU_REG_WAIT_COUNT, 1);
  CmuCommandModel::Inputs in;
  in.request_valid = true;
  in.request = {0, 0, VX_CMU_REG_WAIT_COUNT, false, 0, 0};
  for (unsigned i = 0; i < 8; ++i) {
    tb.require(!tb.ready(in), "wait blocks until target retirement");
    tb.step(in);
    tb.require(!tb.output().response_valid, "blocked wait has no response");
  }
  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_FENCE);
  tb.step();
  tb.dispatch_and_complete();
  tb.require(tb.read(0, VX_CMU_REG_WAIT_COUNT) == 0, "wait returns success at target");
  tb.write(0, VX_CMU_REG_WAIT_COUNT, 2);
  in.protocol_error = true;
  tb.require(tb.ready(in), "protocol failure releases blocked wait");
  tb.step(in);
  tb.require(tb.output().response.data == VX_CMU_ERR_PROTOCOL, "wait returns protocol error");
  tb.reset();
  tb.write(0, VX_CMU_REG_WAIT_COUNT, 0xffffffffu);
  tb.require(tb.read(0, VX_CMU_REG_WAIT_COUNT) == 0, "wait target compares modulo 32 bits");
  tb.reset();
}

void directed(Testbench& tb) {
  constexpr uint32_t other = CMU_TEST_CLIENTS - 1;
  tb.require(tb.read(0, VX_CMU_REG_VERSION) == VX_CMU_ABI_VERSION, "version");
  for (uint32_t core = 0; core < CMU_TEST_CLIENTS; ++core) {
    tb.require(tb.read(core, VX_CMU_REG_STATUS) == 0, "reset status");
    for (uint32_t word = 0; word < VX_CMU_DESC_WORDS; ++word) {
      tb.write(core, VX_CMU_REG_DESC_BASE + 4 * word, 0x1000 * core + word + 1);
    }
  }
  for (uint32_t core = 0; core < CMU_TEST_CLIENTS; ++core) {
    for (uint32_t word = 0; word < VX_CMU_DESC_WORDS; ++word) {
      tb.require(tb.read(core, VX_CMU_REG_DESC_BASE + 4 * word) == 0x1000 * core + word + 1,
                 "client staging isolation");
    }
  }
  tb.write(other, VX_CMU_REG_DOORBELL, VX_CMU_OP_COMPUTE);
  tb.require(tb.output().command.core == other, "snapshot owner");
  for (uint32_t word = 0; word < VX_CMU_DESC_WORDS; ++word) {
    tb.require(tb.output().command.words[word] == 0x1000 * other + word + 1, "snapshot data");
  }
  auto snapshot = tb.output().command.words;
  tb.write(other, VX_CMU_REG_DESC_BASE, 0x12345678);
  tb.require(tb.output().command.words == snapshot, "staging cannot alter pending command");
  tb.write(0, VX_CMU_REG_DOORBELL, 0, VX_CMU_ERR_OPCODE);
  tb.require(tb.read(0, VX_CMU_REG_STATUS) == 1, "busy status while output is stalled");
  tb.dispatch_and_complete(7);
  tb.require(tb.read(other, VX_CMU_REG_DONE_COUNT) == 1, "one retirement");
  tb.require(tb.read(other, VX_CMU_REG_DONE_TAG) == snapshot[0], "tag uses submitted snapshot");
  tb.require(tb.read(other, VX_CMU_REG_DONE_ERROR) == 7, "backend error preserved");
  tb.require(tb.read(other, VX_CMU_REG_STATUS) == 2, "completion status");
  tb.write(other, VX_CMU_REG_DOORBELL, VX_CMU_OP_FENCE);
  tb.require(tb.output().busy && tb.output().command_valid, "fence requires backend synchronization");
  tb.dispatch_and_complete();
  tb.require(tb.read(other, VX_CMU_REG_DONE_COUNT) == 2, "fence retirement");
  tb.require(tb.read(other, VX_CMU_REG_DONE_TAG) == 0x12345678, "fence tag");
  tb.require(tb.read(other, VX_CMU_REG_DONE_ERROR) == 0, "fence error");

#if VX_CFG_CMU_EPILOGUE_ENABLED
  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_EPILOGUE);
  tb.require(tb.output().command.opcode == VX_CMU_OP_EPILOGUE, "epilogue opcode delivered");
  tb.dispatch_and_complete();
#else
  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_EPILOGUE, VX_CMU_ERR_OPCODE);
#endif
  tb.write(0, VX_CMU_REG_VERSION, 1, VX_CMU_ERR_ACCESS);
  tb.write(0, VX_CMU_REG_STATUS, 1, VX_CMU_ERR_ACCESS);
  tb.write(0, VX_CMU_REG_DESC_BASE + 1, 99, VX_CMU_ERR_ACCESS);
  tb.write(0, VX_CMU_REG_DESC_BASE, 99, VX_CMU_ERR_ACCESS, 0x3);
  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_STORE, VX_CMU_ERR_ACCESS, 0);
  tb.write(0, VX_CMU_REG_DOORBELL, 0x10000001, VX_CMU_ERR_OPCODE);
  tb.read(0, VX_CMU_REG_DOORBELL);
  tb.read(0, VX_CMU_REG_DESC_BASE + 4 * VX_CMU_DESC_WORDS);
  if (CMU_TEST_CLIENTS == 1 || CMU_TEST_CLIENTS == 3) {
    tb.read(CMU_TEST_CLIENTS, VX_CMU_REG_STATUS, VX_CMU_ERR_ACCESS);
  }

  for (uint32_t core = 0; core < CMU_TEST_CLIENTS; ++core) {
    for (uint32_t opcode = VX_CMU_OP_LOAD; opcode <= VX_CMU_OP_STORE; ++opcode) {
      auto count = tb.read(core, VX_CMU_REG_DONE_COUNT);
      tb.write(core, VX_CMU_REG_DOORBELL, opcode);
      tb.require(tb.output().command.opcode == opcode, "opcode delivered");
      tb.dispatch_and_complete();
      tb.require(tb.read(core, VX_CMU_REG_DONE_COUNT) == count + 1, "client retirement count");
    }
  }

  tb.reset();
  CmuCommandModel::Inputs in;
  in.request_valid = true;
  in.request = {0, 99, VX_CMU_REG_DESC_BASE, true, 0xaabbccdd, 0xf};
  tb.step(in);
  const auto held = tb.output().response;
  in.request.data = 0xeeeeeeee;
  for (unsigned i = 0; i < 10; ++i) {
    tb.step(in);
    tb.require(!tb.output().request_ready && tb.output().response_valid, "backpressure");
    tb.require(tb.output().response.id == held.id, "held response routing");
  }
  in = {};
  in.response_ready = true;
  tb.step(in);
  tb.require(tb.read(0, VX_CMU_REG_DESC_BASE) == 0xaabbccdd, "stalled write has no effect");

  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_COMPUTE);
  in = {};
  in.command_ready = true;
  tb.step(in);
  in = {};
  in.request_valid = true;
  in.request = {0, 101, VX_CMU_REG_DOORBELL, true, VX_CMU_OP_LOAD, 0xf};
  in.completion_valid = true;
  tb.step(in);
  tb.require(tb.output().response.error == VX_CMU_OK && tb.output().busy,
             "submission on retirement edge enters the queue");
  in = {};
  in.response_ready = true;
  tb.step(in);
  tb.require(tb.read(0, VX_CMU_REG_DONE_COUNT) == 1, "simultaneous completion retained");

  tb.dispatch_and_complete();
  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_LOAD);
  tb.reset();
  tb.require(!tb.output().busy && !tb.output().response_valid, "reset pending command");
  tb.write(0, VX_CMU_REG_DOORBELL, VX_CMU_OP_STORE);
  in = {};
  in.command_ready = true;
  tb.step(in);
  tb.reset();
  tb.require(tb.read(0, VX_CMU_REG_DONE_COUNT) == 0, "reset running command");
  tb.require(tb.read(0, VX_CMU_REG_DESC_BASE) == 0, "reset descriptor");
}

void queued(Testbench& tb) {
  tb.reset();
  for (uint32_t i = 0; i <= VX_CFG_CMU_CMD_QUEUE_DEPTH; ++i) {
    uint32_t core = i % CMU_TEST_CLIENTS;
    tb.write(core, VX_CMU_REG_DESC_BASE, 100 + i);
    tb.write(core, VX_CMU_REG_DOORBELL, i == 0 ? VX_CMU_OP_STORE : VX_CMU_OP_FENCE);
  }
  CmuCommandModel::Inputs in;
  in.request_valid = true;
  in.request = {0, 77, VX_CMU_REG_DOORBELL, true, VX_CMU_OP_COMPUTE, 0xf};
  for (unsigned i = 0; i < 8; ++i) {
    tb.require(!tb.ready(in), "full queue backpressures doorbells");
    tb.step(in);
  }
  tb.require(tb.read(0, VX_CMU_REG_SUBMIT_COUNT) == VX_CFG_CMU_CMD_QUEUE_DEPTH / CMU_TEST_CLIENTS + 1,
             "full queue does not accept stalled submissions");
  for (uint32_t i = 0; i <= VX_CFG_CMU_CMD_QUEUE_DEPTH; ++i) {
    tb.require(tb.output().command_valid, "queued command available");
    tb.require(tb.output().command.core == i % CMU_TEST_CLIENTS, "FIFO preserves owner");
    tb.require(tb.output().command.words[0] == 100 + i, "FIFO preserves snapshot");
    in = {};
    in.command_ready = true;
    tb.step(in);
    in = {};
    in.completion_valid = true;
    tb.step(in);
    tb.step();
  }
  tb.require(!tb.output().busy, "queued prefix drained");
  tb.reset();
}

void randomized(Testbench& tb, uint32_t seed) {
  std::mt19937 rng(seed);
  CmuCommandModel::Inputs in;
  for (uint32_t cycle = 0; cycle < 20000; ++cycle) {
    if (!in.request_valid) {
      in.request_valid = (rng() % 4 != 0);
      in.request.core = rng() % CMU_TEST_CLIENTS;
      in.request.id = rng();
      in.request.write = (rng() & 1);
      in.request.byte_enable = rng() % 16 ? 0xf : 0x3;
      in.request.data = rng();
      switch (rng() % 4) {
      case 0:
        in.request.address = VX_CMU_REG_DESC_BASE + 4 * (rng() % VX_CMU_DESC_WORDS);
        break;
      case 1:
        in.request.address = VX_CMU_REG_DOORBELL;
        in.request.write = true;
        in.request.data = rng() % 6;
        break;
      case 2: in.request.address = 4 * (rng() % 6); break;
      default: in.request.address = rng() % 4096; break;
      }
    }
    in.reset = (rng() % 500 == 0);
    in.response_ready = (rng() % 4 != 0);
    in.command_ready = (rng() % 5 == 0);
    in.prefetch_ready = (rng() % 3 != 0);
    in.completion_valid = tb.output().completion_ready && (rng() % 8 == 0);
    in.completion_error = rng();
    const bool accepted = in.request_valid && tb.ready(in);
    tb.step(in);
    if (accepted || in.reset) {
      in.request_valid = false;
    }
  }
  tb.reset();
}

}

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  try {
    std::string trace_prefix;
    if (argc == 2) {
      trace_prefix = argv[1];
    } else if (argc > 2) {
      throw std::runtime_error("usage: cmu_cmd [trace-prefix]");
    }
    Testbench tb(trace_prefix);
    prefetch(tb);
    blocking_wait(tb);
    directed(tb);
    queued(tb);
    for (uint32_t seed : {1u, 254u, 0xc0ffeeu}) {
      randomized(tb, seed);
    }
    std::cout << "PASS: CMU command block, " << CMU_TEST_CLIENTS << " clients, "
              << tb.cycles() << " cycles checked (directed + 3 random seeds)\n";
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
