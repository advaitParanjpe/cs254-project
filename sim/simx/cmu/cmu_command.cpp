#include "cmu_command.h"
#include <stdexcept>

namespace vortex {

CmuCommandModel::CmuCommandModel(uint32_t clients) : clients_(clients) {
  if (clients == 0) {
    throw std::invalid_argument("CMU requires at least one client");
  }
}

void CmuCommandModel::reset() {
  for (auto& client : clients_) {
    client = Client{};
  }
  state_ = State::Idle;
  response_valid_ = false;
  response_ = {};
  command_ = {};
}

CmuCommandModel::Outputs CmuCommandModel::outputs() const {
  Outputs out;
  out.request_ready = !response_valid_;
  out.response_valid = response_valid_;
  out.response = response_;
  out.command_valid = state_ == State::Pending;
  out.command = command_;
  out.completion_ready = state_ == State::Running;
  out.busy = state_ != State::Idle;
  return out;
}

void CmuCommandModel::complete(uint32_t core, uint32_t tag, uint32_t error) {
  auto& client = clients_.at(core);
  ++client.done_count;
  client.done_tag = tag;
  client.done_error = error;
  client.done_valid = true;
}

CmuMmioResponse CmuCommandModel::access(const CmuMmioRequest& request,
                                       bool was_busy) {
  CmuMmioResponse response{request.id, 0, VX_CMU_OK};
  if (request.core >= clients_.size() || (request.address & 3)
      || (request.write && request.byte_enable != 0xf)) {
    response.error = VX_CMU_ERR_ACCESS;
    return response;
  }
  auto& client = clients_.at(request.core);
  if (request.address >= VX_CMU_REG_DESC_BASE
      && request.address < VX_CMU_REG_DESC_BASE + 4 * VX_CMU_DESC_WORDS) {
    auto& word = client.staging.at((request.address - VX_CMU_REG_DESC_BASE) / 4);
    if (request.write) {
      word = request.data;
    } else {
      response.data = word;
    }
    return response;
  }
  if (!request.write) {
    switch (request.address) {
    case VX_CMU_REG_VERSION: response.data = VX_CMU_ABI_VERSION; break;
    case VX_CMU_REG_STATUS:
      response.data = uint32_t(was_busy) | (uint32_t(client.done_valid) << 1);
      break;
    case VX_CMU_REG_DONE_COUNT: response.data = client.done_count; break;
    case VX_CMU_REG_DONE_TAG: response.data = client.done_tag; break;
    case VX_CMU_REG_DONE_ERROR: response.data = client.done_error; break;
    default: response.error = VX_CMU_ERR_ACCESS; break;
    }
    return response;
  }
  if (request.address != VX_CMU_REG_DOORBELL) {
    response.error = VX_CMU_ERR_ACCESS;
  } else if (request.data < VX_CMU_OP_LOAD || request.data > VX_CMU_OP_FENCE) {
    response.error = VX_CMU_ERR_OPCODE;
  } else if (was_busy) {
    response.error = VX_CMU_ERR_BUSY;
  } else if (request.data == VX_CMU_OP_FENCE) {
    complete(request.core, client.staging[0], VX_CMU_OK);
  } else {
    command_ = {request.core, request.data, client.staging};
    state_ = State::Pending;
  }
  return response;
}

void CmuCommandModel::tick(const Inputs& inputs) {
  if (inputs.reset) {
    reset();
    return;
  }
  const auto before = outputs();
  // Reads on a completion edge observe the pre-edge completion registers.
  if (inputs.request_valid && before.request_ready) {
    response_ = access(inputs.request, before.busy);
    response_valid_ = true;
  } else if (inputs.response_ready && before.response_valid) {
    response_valid_ = false;
  }
  if (before.command_valid && inputs.command_ready) {
    state_ = State::Running;
  }
  if (before.completion_ready && inputs.completion_valid) {
    complete(before.command.core, before.command.words[0], inputs.completion_error);
    state_ = State::Idle;
  }
}

}
