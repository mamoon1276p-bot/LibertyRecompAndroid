#include <cassert>
#include <iostream>
#include "rex/ui/frame_pacer.h"
#include "rex/ui/paint_wakeup_state.h"
#include "rex/ui/publication_progress.h"
#include "onyx_pipeline_lookahead.h"
#include "onyx_hint_policy.h"

using namespace rex::ui;
using namespace rex::graphics::gta4_native;
using namespace onyx_power;

int main() {
  FramePacer p;
  PublicationProgress progress;
  PaintWakeupState wake;
  constexpr uint64_t t = 1'000'000'000;
  p.Configure(120, t);
  progress.Publish(9);
  assert(!p.Plan(t).delay_ns);
  p.Queued(t);
  progress.Accept(9);
  assert(!progress.pending());
  auto delay = p.RepeatDelayNs(t + 1'000'000, progress.pending(), true);
  assert(delay == 32'333'333);
  auto timer = wake.Request(t + 1'000'000 + delay);
  progress.Publish(10);
  auto immediate = wake.Request(t + 9'000'000);
  assert(immediate && !wake.Complete(timer) && wake.Complete(immediate));
  assert(!p.RepeatDelayNs(t + 9'000'000, progress.pending(), true));
  assert(!p.Plan(t + 9'000'000).delay_ns);
  assert(!p.RepeatDelayNs(t + 9'000'000, false, false));
  assert(!p.RepeatDelayNs(t + 34'000'000, false, true));
  p.SetMinimumInterval(16'666'666);
  assert(!p.RepeatDelayNs(t + 10'000'000, false, true));
  p.SetMinimumInterval(0);
  p.Configure(60, t + 10'000'000);
  assert(!p.RepeatDelayNs(t + 11'000'000, false, true));
  assert(!p.Plan(t + 11'000'000).delay_ns);
  p.Queued(t + 11'000'000);
  assert(p.RepeatDelayNs(t + 12'000'000, false, true));
  p.Reset();
  assert(!p.RepeatDelayNs(t + 12'000'000, false, true));
  for (uint32_t fps : {0u, 30u, 40u}) {
    p.Configure(fps, t);
    assert(!p.Plan(t).delay_ns);
    p.Queued(t);
    assert(!p.RepeatDelayNs(t + 100, false, true));
  }
  OnyxPipelineLookahead warm;
  auto admit = [&](uint64_t key) { return warm.Try(key, 1, 2, 3, 4, 5, 6); };
  assert(!admit(1));
  warm.BeginFrame(true);
  assert(!admit(0));
  for (size_t k = 1; k <= warm.kAttemptsPerFrame; ++k) {
    assert(admit(k) && !admit(k));
  }
  assert(!warm.available() && !admit(12345));
  warm.BeginFrame(true);
  assert(!admit(warm.kAttemptsPerFrame) && admit(12345));
  warm.BeginFrame(false);
  assert(!admit(67890));
  assert(OnyxCpuSampleDue(1, 0, 12, false) && OnyxCpuSampleDue(2, 1, 12, true));
  assert(!OnyxCpuSampleDue(2, 1, 12, false) && OnyxCpuSampleDue(13, 1, 12, false));
  assert(OnyxCpuSampleDue(3, UINT32_MAX - 8, 12, false));
  int samples = 0;
  for (uint32_t i = 1, previous = 0; i <= 960; ++i) {
    if (OnyxCpuSampleDue(i, previous, 12, false)) { previous = i; ++samples; }
  }
  assert(samples == 80);
  assert(TickMicros(false, 60) == 200000 && TickMicros(true, 60) == 16666);
  assert(TickMicros(true, 0) == 200000);
  Retry retry;
  for (auto seconds : {10u, 20u, 40u, 80u, 120u, 120u}) assert(retry.FailureSeconds() == seconds);
  retry.Success();
  assert(retry.FailureSeconds() == 10);
  std::cout << "Onyx timing, prewarming, sampling and hint policies PASS\n";
}
