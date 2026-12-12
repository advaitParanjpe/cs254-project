#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include <deque>
#include <VX_config.h>
#include <VX_types.h>

namespace vortex {

using CmuDescriptor = std::array<uint32_t, VX_CMU_DESC_WORDS>;

struct CmuCommand {
  uint32_t core = 0;
  uint32_t opcode = 0;
  CmuDescriptor words{};
};

struct CmuMmioRequest {
  uint32_t core = 0;
  uint32_t id = 0;
  uint16_t address = 0;
  bool write = false;
  uint32_t data = 0;
  uint8_t byte_enable = 0xf;
};

struct CmuMmioResponse {
  uint32_t id = 0;
  uint32_t data = 0;
  uint32_t error = VX_CMU_OK;
};

class CmuCommandModel {
public:
  struct Inputs {
    bool reset = false;
    bool request_valid = false;
    CmuMmioRequest request{};
    bool response_ready = false;
    bool command_ready = false;
    bool completion_valid = false;
    uint32_t completion_error = 0;
    uint32_t slot_status = 0;
    bool protocol_error = false;
    bool prefetch_ready = false;
  };

  struct Outputs {
    bool request_ready = true;
    bool response_valid = false;
    CmuMmioResponse response{};
    bool command_valid = false;
    CmuCommand command{};
    bool completion_ready = false;
    bool busy = false;
    bool prefetch_valid = false, prefetch_slot = false;
    uint32_t prefetch_m = 0;
  };

  explicit CmuCommandModel(uint32_t clients);
  Outputs outputs() const;
  Outputs outputs(const Inputs& inputs) const;
  void tick(const Inputs& inputs);

private:
  enum class State { Idle, Pending, Running };
  struct Client {
    CmuDescriptor staging{};
    uint32_t done_count = 0;
    uint32_t submit_count = 0;
    uint32_t wait_count = 0;
    uint32_t sticky_error = 0;
    uint32_t done_tag = 0;
    uint32_t done_error = 0;
    bool done_valid = false;
  };

  void reset();
  CmuMmioResponse access(const CmuMmioRequest& request, bool was_busy, const Inputs& inputs);
  void complete(uint32_t core, uint32_t tag, uint32_t error);

  std::vector<Client> clients_;
  State state_ = State::Idle;
  bool response_valid_ = false;
  CmuMmioResponse response_{};
  CmuCommand command_{};
  std::deque<CmuCommand> queue_;
  uint32_t response_core_ = 0;
};

}
