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
  queue_.clear();
  response_core_ = 0;
}

CmuCommandModel::Outputs CmuCommandModel::outputs() const {
  return outputs(Inputs{});
}

CmuCommandModel::Outputs CmuCommandModel::outputs(const Inputs& in) const {
  Outputs out;
  const auto& r = in.request;
  bool doorbell = r.write && r.address == VX_CMU_REG_DOORBELL
      && r.byte_enable == 0xf && r.core < clients_.size()
      && r.data >= VX_CMU_OP_LOAD && r.data <= (VX_CFG_CMU_EPILOGUE_ENABLED ? VX_CMU_OP_EPILOGUE : VX_CMU_OP_FENCE);
  out.request_ready = !response_valid_ && !(doorbell && queue_.size() == VX_CFG_CMU_CMD_QUEUE_DEPTH);
  if (!r.write && r.address == VX_CMU_REG_WAIT_COUNT && r.core < clients_.size()) {
    const auto& client = clients_[r.core];
    out.request_ready &= int32_t(client.done_count - client.wait_count) >= 0
        || client.sticky_error || in.protocol_error;
  }
  const bool valid_prefetch = VX_CFG_CMU_PREFETCH_ENABLED && r.write
      && r.address == VX_CMU_REG_PREFETCH && r.byte_enable == 0xf
      && r.core < clients_.size() && !(r.data >> 17)
      && (r.data & 0xffff) && (r.data & 0xffff) <= VX_CFG_CMU_TILE_M;
  out.prefetch_valid = in.request_valid && !response_valid_ && valid_prefetch;
  out.prefetch_slot = (r.data >> 16) & 1;
  out.prefetch_m = r.data & 0xffff;
  out.request_ready &= !valid_prefetch || in.prefetch_ready;
  out.response_valid = response_valid_;
  out.response = response_;
  out.command_valid = state_ == State::Pending;
  out.command = command_;
  out.completion_ready = state_ == State::Running;
  out.busy = state_ != State::Idle || !queue_.empty();
  return out;
}

void CmuCommandModel::complete(uint32_t core, uint32_t tag, uint32_t error) {
  auto& client = clients_.at(core);
  ++client.done_count;
  client.done_tag = tag;
  client.done_error = error;
  client.done_valid = true;
  if (error && !client.sticky_error) {
    client.sticky_error = error;
  }
}

CmuMmioResponse CmuCommandModel::access(const CmuMmioRequest& request,
                                       bool was_busy, const Inputs& inputs) {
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
    case VX_CMU_REG_SUBMIT_COUNT: response.data = client.submit_count; break;
    case VX_CMU_REG_SLOT_STATUS: response.data = inputs.slot_status; break;
    case VX_CMU_REG_WAIT_COUNT:
    case VX_CMU_REG_PREFETCH:
    case VX_CMU_REG_ERROR:
      response.data = inputs.protocol_error ? VX_CMU_ERR_PROTOCOL : client.sticky_error;
      break;
    default: response.data = 0; break;
    }
    return response;
  }
  if (request.address == VX_CMU_REG_PREFETCH) {
    if (!VX_CFG_CMU_PREFETCH_ENABLED || (request.data >> 17)
        || !(request.data & 0xffff) || (request.data & 0xffff) > VX_CFG_CMU_TILE_M) {
      response.error = VX_CMU_ERR_ARGUMENT;
    }
  } else if (request.address == VX_CMU_REG_WAIT_COUNT) {
    client.wait_count = request.data;
  } else if (request.address == VX_CMU_REG_ERROR && request.data == 0) {
    client.sticky_error = 0;
  } else if (request.address != VX_CMU_REG_DOORBELL) {
    response.error = VX_CMU_ERR_ACCESS;
  } else if (request.data < VX_CMU_OP_LOAD || request.data > (VX_CFG_CMU_EPILOGUE_ENABLED ? VX_CMU_OP_EPILOGUE : VX_CMU_OP_FENCE)) {
    response.error = VX_CMU_ERR_OPCODE;
  } else {
    queue_.push_back({request.core, request.data, client.staging});
    ++client.submit_count;
  }
  return response;
}

void CmuCommandModel::tick(const Inputs& inputs) {
  if (inputs.reset) {
    reset();
    return;
  }
  const auto before = outputs(inputs);
  const bool pop = state_ == State::Idle && !queue_.empty();
  CmuCommand head = pop ? queue_.front() : CmuCommand{};
  const auto old_response = response_;
  const auto old_core = response_core_;
  const uint32_t old_sticky = old_core < clients_.size() ? clients_[old_core].sticky_error : 0;
  // Reads on a completion edge observe the pre-edge completion registers.
  if (inputs.request_valid && before.request_ready) {
    response_ = access(inputs.request, before.busy, inputs);
    response_core_ = inputs.request.core;
    response_valid_ = true;
  } else if (inputs.response_ready && before.response_valid) {
    response_valid_ = false;
  }
  if (pop) {
    command_ = head;
    queue_.pop_front();
    state_ = State::Pending;
  }
  if (before.command_valid && inputs.command_ready) {
    state_ = State::Running;
  }
  if (before.completion_ready && inputs.completion_valid) {
    complete(before.command.core, before.command.words[0], inputs.completion_error);
    state_ = State::Idle;
  }
  if (before.response_valid && old_response.error && old_core < clients_.size() && !old_sticky) {
    clients_[old_core].sticky_error = old_response.error;
  }
}

}
