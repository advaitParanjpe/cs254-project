#pragma once

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <vector>

namespace vortex {

// VX_scoreboard uses sticky round-robin up to eight warps, then sticky matrix.
class IssueArbiter {
public:
  explicit IssueArbiter(uint32_t size)
    : order_(size) {
    assert(size != 0);
    reset();
  }

  template <typename Requests>
  uint32_t select(const Requests& requests) const {
    if (last_ < order_.size() && requests[last_])
      return last_;
    for (uint32_t i = 0; i < order_.size(); ++i) {
      auto index = order_.size() > 8 ? order_[i] : (next_ + i) % order_.size();
      if (requests[index])
        return index;
    }
    return uint32_t(-1);
  }

  // Priority changes only when the operand stage accepts the selected warp.
  void accept(uint32_t index) {
    assert(index < order_.size());
    if (index != last_) {
      next_ = (index + 1) % order_.size();
      if (order_.size() > 8) {
        auto pos = std::find(order_.begin(), order_.end(), index);
        std::rotate(pos, pos + 1, order_.end());
      }
      last_ = index;
    }
  }

  void reset() {
    last_ = order_.size();
    next_ = 0;
    for (uint32_t i = 0; i < order_.size(); ++i)
      order_[i] = order_.size() - 1 - i;
  }

private:
  std::vector<uint32_t> order_;
  uint32_t last_;
  uint32_t next_;
};

} // namespace vortex
