#pragma once
#include <algorithm>
#include <cstdint>

namespace onyx_power {
// Only a live session can consume work reports at the frame cadence.
constexpr uint32_t TickMicros(bool active, uint32_t fps) {
  return active && fps ? 1'000'000u / fps : 200'000u;
}

class Retry {
 public:
  uint32_t FailureSeconds() {
    const auto wait = next_;
    next_ = std::min(120u, next_ * 2);
    return wait;
  }
  void Success() { next_ = 10; }
 private:
  uint32_t next_ = 10;
};
}  // namespace onyx_power
