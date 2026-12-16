#pragma once
#include <cstdint>

namespace gta4::streaming {
// Called at the verified stream.ini parser boundary, before the original setters.
void Initialize(uint8_t* base);
void FlushTrace();
struct StatsSnapshot {
  uint64_t epoch = 0, latency_ns = 0, reloads = 0, state_changes = 0, world_requests = 0;
  uint32_t pending = 0;
};
bool TryStatsSnapshot(StatsSnapshot& out);
// Drains the bounded trace before window-close hard exit or orderly shutdown.
void FinishTrace();
}  // namespace gta4::streaming
