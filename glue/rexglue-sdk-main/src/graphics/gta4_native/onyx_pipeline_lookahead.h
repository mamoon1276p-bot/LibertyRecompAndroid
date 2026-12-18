#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace rex::graphics::gta4_native {

// Recorder-owned filter for speculative work only. A collision can lose a
// warming opportunity but cannot select a pipeline or suppress a real draw.
// No borrowed shader pointer or Vulkan object survives in this table.
class OnyxPipelineLookahead {
 public:
  static constexpr size_t kAttemptsPerFrame = 8;
  void BeginFrame(bool enabled) { remaining_ = enabled ? kAttemptsPerFrame : 0; }
  bool available() const { return remaining_ != 0; }

  bool Try(uint64_t state, uint32_t vs, uint32_t ps, uint32_t layout,
           uint32_t color_format, uint32_t depth_format, uint32_t draw_kind) {
    if (!remaining_ || !state) return false;
    uint64_t key = state;
    const auto mix = [&key](uint64_t part) {
      key ^= part + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);
    };
    mix((uint64_t(vs) << 32) | ps);
    mix((uint64_t(layout) << 32) | draw_kind);
    mix((uint64_t(color_format) << 32) | depth_format);
    key *= 0xbf58476d1ce4e5b9ull;
    auto& slot = seen_[key >> 53];
    if (slot == key) return false;
    slot = key;
    --remaining_;
    return true;
  }

 private:
  std::array<uint64_t, 2048> seen_{};
  size_t remaining_ = 0;
};

// The CPU recorder starts before the GPU profile frame is reserved. Align its
// expensive per-command scopes with the GPU sampling interval, including wrap.
constexpr bool OnyxCpuSampleDue(uint32_t frame, uint32_t last, uint32_t interval, bool arm) {
  return frame && (arm || !last || uint32_t(frame - last) >= interval);
}
}  // namespace rex::graphics::gta4_native
