#pragma once
#include <cstdint>
#include <stdexcept>

namespace vortex {
class CmuWriteWindow {
public:
  struct Outputs {
    bool write_ready, request_valid, request_write, response_ready, empty;
    uint64_t address;
  };
  explicit CmuWriteWindow(uint32_t window) : window_(window) {
    if (!window) {
      throw std::invalid_argument("CMU write window must be positive");
    }
  }
  Outputs outputs(bool valid, uint64_t address, bool ready) const {
    const bool capacity = outstanding_ < window_;
    return {!pending_ && capacity && ready, pending_ || (capacity && valid),
            !pending_, outstanding_ != 0, !pending_ && outstanding_ == 0,
            pending_ ? address_ : address};
  }
  void tick(bool reset, bool valid, uint64_t address, bool ready, bool response) {
    auto out = outputs(valid, address, ready);
    if (reset) {
      pending_ = false;
      outstanding_ = 0;
      address_ = 0;
      return;
    }
    const bool read = out.request_valid && ready && !out.request_write;
    if (valid && out.write_ready) {
      address_ = address;
      pending_ = true;
    }
    if (read) {
      pending_ = false;
    }
    outstanding_ += uint32_t(read);
    outstanding_ -= uint32_t(response && out.response_ready);
  }
private:
  uint32_t window_, outstanding_ = 0;
  bool pending_ = false;
  uint64_t address_ = 0;
};
}
