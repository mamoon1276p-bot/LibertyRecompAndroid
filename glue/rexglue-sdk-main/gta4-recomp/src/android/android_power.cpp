// Power and heat: Android's performance hint (ADPF) and thermal headroom.
//
// Left alone, the CPU governor sees busy threads and raises the clocks of
// their cores toward the maximum, although a frame only has to be ready every
// 33 ms: the extra speed turns into idle time and heat. A performance hint
// session tells the system how long each frame's work took against its
// target, so it can pick the lowest clocks that still meet the target (and
// boost early when a frame runs long). The session holds the busiest threads
// of the process, re-ranked every two seconds like the thread pinning, and
// once per frame period it reports the largest CPU time any of them used.
//
// Thermal headroom (0 = cool, 1 = the device starts throttling) is read every
// two seconds and logged. With android_thermal_guard the draw distance is
// lowered before the device throttles and restored once it has cooled down,
// trading distant detail for steady clocks instead of a throttled frame rate.
// Devices without a thermal HAL report no headroom (the Retroid Pocket 5, for
// one); the guard then follows the GPU temperature instead.
//
// Both APIs are looked up at run time (performance hints need Android 13,
// thermal headroom Android 11) and need the device's power and thermal HALs;
// without them the hints are skipped.
#include <dirent.h>
#include <dlfcn.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <android/log.h>

#include <rex/cvar.h>
#include "../gta4_streaming_hooks.h"
#include "onyx_hint_policy.h"

REXCVAR_DEFINE_BOOL(android_perf_hint, true, "GTA IV/Performance",
                    "Report each frame's work to Android's performance hint API so the CPU "
                    "clocks follow the frame budget instead of running at the maximum");
REXCVAR_DEFINE_DOUBLE(android_perf_hint_target_ms, 30.0, "GTA IV/Performance",
                      "Work time per frame the performance hint asks for (a margin below the "
                      "33.3 ms of 30 FPS)")
    .range(8.0, 33.0);
REXCVAR_DEFINE_BOOL(android_thermal_guard, false, "GTA IV/Performance",
                    "Lower the draw distance when Android forecasts thermal throttling and "
                    "restore it after the device has cooled down");
REXCVAR_DEFINE_DOUBLE(android_thermal_guard_hot_c, 78.0, "GTA IV/Performance",
                      "Thermal guard without thermal headroom: GPU temperature (C) that lowers "
                      "the draw distance")
    .range(50.0, 110.0);
REXCVAR_DEFINE_DOUBLE(android_thermal_guard_cool_c, 68.0, "GTA IV/Performance",
                      "Thermal guard without thermal headroom: GPU temperature (C) that restores "
                      "the draw distance")
    .range(40.0, 100.0);

REXCVAR_DECLARE(double, gta4_draw_distance_scale);
REXCVAR_DECLARE(uint32_t, gta4_frame_limit);

REXCVAR_DEFINE_BOOL(onyx_adaptive_perf_hint, true, "GTA IV/Performance",
                    "Match Android CPU hint cadence to the frame cap, up to a 60 FPS target");

namespace {

using APerformanceHintManager = struct APerformanceHintManager;
using APerformanceHintSession = struct APerformanceHintSession;
using AThermalManager = struct AThermalManager;

struct Api {
  APerformanceHintManager* (*get_manager)() = nullptr;
  APerformanceHintSession* (*create_session)(APerformanceHintManager*, const int32_t*, size_t,
                                             int64_t) = nullptr;
  int (*update_target)(APerformanceHintSession*, int64_t) = nullptr;
  int (*report_actual)(APerformanceHintSession*, int64_t) = nullptr;
  void (*close_session)(APerformanceHintSession*) = nullptr;
  AThermalManager* (*thermal_acquire)() = nullptr;
  float (*thermal_headroom)(AThermalManager*, int) = nullptr;
};

Api LoadApi() {
  Api api;
  void* library = dlopen("libandroid.so", RTLD_NOW);
  if (!library) return api;
  const auto find = [library](auto& function, const char* name) {
    function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name));
  };
  find(api.get_manager, "APerformanceHint_getManager");
  find(api.create_session, "APerformanceHint_createSession");
  find(api.update_target, "APerformanceHint_updateTargetWorkDuration");
  find(api.report_actual, "APerformanceHint_reportActualWorkDuration");
  find(api.close_session, "APerformanceHint_closeSession");
  find(api.thermal_acquire, "AThermal_acquireManager");
  find(api.thermal_headroom, "AThermal_getThermalHeadroom");
  return api;
}

// CPU time a thread of this process has used (CPUCLOCK_SCHED, per thread).
int64_t ThreadCpuNanoseconds(pid_t tid) {
  const clockid_t clock = clockid_t((~unsigned(tid) << 3) | 6u);
  timespec time{};
  if (clock_gettime(clock, &time) != 0) return -1;
  return int64_t(time.tv_sec) * 1000000000 + time.tv_nsec;
}

// The busiest threads over the last interval, by CPU time.
// Adreno GPU temperature in degrees C (kgsl reports millidegrees); NaN if absent.
float GpuTemperature() {
  float value = __builtin_nanf("");
  if (FILE* file = std::fopen("/sys/class/kgsl/kgsl-3d0/temp", "r")) {
    long raw = 0;
    if (std::fscanf(file, "%ld", &raw) == 1) value = raw > 1000 ? float(raw) / 1000.0f : float(raw);
    std::fclose(file);
  }
  return value;
}

struct RankSample {
  int64_t total_cpu_ns = 0;
  int64_t max_thread_cpu_ns = 0;
  size_t measured_threads = 0;
};

std::vector<pid_t> BusiestThreads(std::unordered_map<pid_t, int64_t>& previous, size_t count,
                                  RankSample& sample) {
  std::vector<std::pair<int64_t, pid_t>> usage;
  std::unordered_map<pid_t, int64_t> current;
  if (DIR* directory = opendir("/proc/self/task")) {
    while (dirent* entry = readdir(directory)) {
      const pid_t tid = pid_t(std::atoi(entry->d_name));
      if (tid <= 0) continue;
      const int64_t time = ThreadCpuNanoseconds(tid);
      if (time < 0) continue;
      current[tid] = time;
      const auto old = previous.find(tid);
      if (old != previous.end() && time > old->second) usage.emplace_back(time - old->second, tid);
    }
    closedir(directory);
  }
  previous.swap(current);
  for (const auto& entry : usage) {
    sample.total_cpu_ns += entry.first;
    sample.max_thread_cpu_ns = std::max(sample.max_thread_cpu_ns, entry.first);
    ++sample.measured_threads;
  }
  std::sort(usage.rbegin(), usage.rend());
  std::vector<pid_t> result;
  for (size_t i = 0; i < usage.size() && i < count; ++i) {
    // Threads that used under 5% of the interval carry no frame work.
    if (usage[i].first < 100'000'000) break;
    result.push_back(usage[i].second);
  }
  std::sort(result.begin(), result.end());
  return result;
}

// Cap the experimental target at 60, even with the game unlocked or capped at
// 120. This avoids asking for unsustainable 120 FPS clocks on a phone.
constexpr uint32_t HintFps(uint32_t cap, bool adaptive) {
  return adaptive ? (cap == 0 || cap >= 60 ? 60 : std::max(cap, 30u)) : 30;
}
static_assert(HintFps(30, true) == 30 && HintFps(40, true) == 40 &&
              HintFps(60, true) == 60 && HintFps(120, true) == 60 &&
              HintFps(0, true) == 60 && HintFps(120, false) == 30);

uint32_t CurrentHintFps() {
  return HintFps(REXCVAR_GET(gta4_frame_limit), REXCVAR_GET(onyx_adaptive_perf_hint));
}

int64_t HintTargetNs(uint32_t fps) {
  return int64_t(std::clamp(REXCVAR_GET(android_perf_hint_target_ms) * 30.0 / fps,
                            8.0, 33.0) * 1e6);
}

int64_t ReadLong(const char* path) {
  long long value = -1;
  if (FILE* file = std::fopen(path, "r")) {
    if (std::fscanf(file, "%lld", &value) != 1) value = -1;
    std::fclose(file);
  }
  return value;
}

int64_t ReadRssKb() {
  long long rss = -1;
  if (FILE* file = std::fopen("/proc/self/status", "r")) {
    char line[256];
    while (std::fgets(line, sizeof(line), file)) {
      if (std::sscanf(line, "VmRSS: %lld kB", &rss) == 1) break;
    }
    std::fclose(file);
  }
  return rss;
}

FILE* OpenPowerCapture() {
  const char* capture = std::getenv("LIBERTY_ONYX_CAPTURE");
  const char* root = std::getenv("XDG_DATA_HOME");
  if (!capture || std::string(capture) != "1" || !root || !*root) return nullptr;
  FILE* file = std::fopen((std::string(root) + "/onyx-power.csv").c_str(), "w");
  if (file) {
    std::fputs("clock_ns,interval_ns,frame_cap,hint_fps,hint_target_ns,hint_active,"
               "sampled_threads,cpu_total_ns,cpu_busiest_ns,rss_kb,gpu_clock_raw,"
               "gpu_temp_c,thermal_headroom,hint_api,hint_manager,hint_create_attempts,"
               "hint_create_failures,hint_update_failures,hint_report_failures\n", file);
    std::fflush(file);
  }
  return file;
}

void PowerLoop() {
  const Api api = LoadApi();
  const bool hints = api.get_manager && api.create_session && api.update_target &&
                     api.report_actual && api.close_session;
  // AThermal_acquireManager is API 30, AThermal_getThermalHeadroom API 31:
  // Android 11 has the manager without the headroom (issue #58).
  AThermalManager* thermal =
      api.thermal_acquire && api.thermal_headroom ? api.thermal_acquire() : nullptr;
  APerformanceHintManager* manager = hints ? api.get_manager() : nullptr;
  __android_log_print(ANDROID_LOG_WARN, "LibertyRecomp", "power: performance hints %s, thermal headroom %s",
                      manager ? "available" : "unavailable", thermal ? "available" : "unavailable");

  using Clock = std::chrono::steady_clock;
  uint32_t hint_fps = 30;  // wait until the first tick before reading runtime CVars
  auto period = std::chrono::microseconds(1000000 / hint_fps);
  FILE* power_capture = OpenPowerCapture();
  FILE* stream_capture = nullptr;
  if (power_capture) {
    const char* root = std::getenv("XDG_DATA_HOME");
    if (root && *root) {
      stream_capture = std::fopen((std::string(root) + "/onyx-streaming.csv").c_str(), "w");
      if (stream_capture) {
        std::fputs("clock_ns,epoch,pending,world_ready_latency_ns,reloads,state_changes,world_requests\n",
                   stream_capture);
        std::fflush(stream_capture);
      }
    }
  }
  uint32_t hint_create_attempts = 0, hint_create_failures = 0;
  uint32_t hint_update_failures = 0, hint_report_failures = 0;
  onyx_power::Retry retry;
  auto next_session_retry = Clock::now();
  constexpr auto kRankInterval = std::chrono::seconds(2);
  APerformanceHintSession* session = nullptr;
  std::vector<pid_t> threads;
  std::vector<int64_t> thread_times;
  std::unordered_map<pid_t, int64_t> rank_times;
  int64_t target_ns = 0;
  auto next_rank = Clock::now();
  auto previous_rank = next_rank;
  auto next_thermal = next_rank;
  auto next_tick = Clock::now() + period;
  auto next_log = Clock::now() + std::chrono::seconds(10);
  float headroom = __builtin_nanf("");
  float gpu_temperature = __builtin_nanf("");
  double guard_saved_scale = 0.0;  // the draw distance the guard lowered; 0 = not lowered
  double reported_sum_ms = 0.0;
  uint32_t reported = 0;

  for (;;) {
    std::this_thread::sleep_until(next_tick);
    const auto now = Clock::now();
    const uint32_t wanted_fps = CurrentHintFps();
    const bool hints_enabled = manager && REXCVAR_GET(android_perf_hint);
    // An unavailable HAL cannot benefit from 60 wakeups per second.
    const auto wanted_period = std::chrono::microseconds(
        onyx_power::TickMicros(hints_enabled && session, wanted_fps));
    if (wanted_fps != hint_fps || period != wanted_period) {
      hint_fps = wanted_fps;
      period = wanted_period;
      next_tick = now + period;
      std::fill(thread_times.begin(), thread_times.end(), -1);
    } else {
      next_tick += period;
      if (next_tick < now) {
        next_tick = now + period;
        std::fill(thread_times.begin(), thread_times.end(), -1);
      }
    }

    const bool enabled = hints_enabled;
    if (!enabled && session) {
      api.close_session(session);
      session = nullptr;
    }

    if (now >= next_rank) {
      next_rank = now + kRankInterval;
      RankSample sample{};
      // During an unsupported HAL backoff, only a capture needs /proc ranks.
      // Re-prime once before the next attempt to avoid averaging old work.
      const bool rank = power_capture || (enabled &&
          (session || now + kRankInterval >= next_session_retry));
      auto busiest = rank ? BusiestThreads(rank_times, 4, sample) : std::vector<pid_t>{};
      if (!rank) rank_times.clear();
      // The API consumes a set. A permutation of the same four threads
      // should not tear down an otherwise healthy hint session.
      std::sort(busiest.begin(), busiest.end());
      const int64_t interval_ns =
          std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous_rank).count();
      previous_rank = now;
      if (enabled && ((session && busiest != threads) ||
                     (!session && !busiest.empty() && now >= next_session_retry))) {
        if (session) api.close_session(session);
        session = nullptr;
        threads = busiest;
        thread_times.assign(threads.size(), -1);
        if (!threads.empty()) {
          std::vector<int32_t> ids(threads.begin(), threads.end());
          target_ns = HintTargetNs(hint_fps);
          ++hint_create_attempts;
          session = api.create_session(manager, ids.data(), ids.size(), target_ns);
          if (!session) {
            ++hint_create_failures;
            next_session_retry = now + std::chrono::seconds(retry.FailureSeconds());
          } else {
            retry.Success();
          }
        }
      }
      // Android thermal headroom should not be queried more than once per 10 s.
      if (now >= next_thermal) {
        next_thermal = now + std::chrono::seconds(10);
        headroom = thermal ? api.thermal_headroom(thermal, 10) : __builtin_nanf("");
      }
      gpu_temperature = GpuTemperature();
      if (power_capture && sample.measured_threads && interval_ns > 0) {
        const auto clock_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
        int64_t gpu_clock = ReadLong("/sys/class/kgsl/kgsl-3d0/gpuclk");
        if (gpu_clock < 0) gpu_clock = ReadLong("/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq");
        std::fprintf(power_capture, "%lld,%lld,%u,%u,%lld,%d,%zu,%lld,%lld,%lld,%lld,%.2f,%.3f,%d,%d,%u,%u,%u,%u\n",
                     static_cast<long long>(clock_ns), static_cast<long long>(interval_ns),
                     REXCVAR_GET(gta4_frame_limit), hint_fps,
                     static_cast<long long>(HintTargetNs(hint_fps)), session ? 1 : 0,
                     sample.measured_threads, static_cast<long long>(sample.total_cpu_ns),
                     static_cast<long long>(sample.max_thread_cpu_ns),
                     static_cast<long long>(ReadRssKb()), static_cast<long long>(gpu_clock),
                     gpu_temperature, headroom, hints ? 1 : 0, manager ? 1 : 0,
                     hint_create_attempts, hint_create_failures, hint_update_failures,
                     hint_report_failures);
        std::fflush(power_capture);
        gta4::streaming::StatsSnapshot stats{};
        if (stream_capture && gta4::streaming::TryStatsSnapshot(stats)) {
          std::fprintf(stream_capture, "%lld,%llu,%u,%llu,%llu,%llu,%llu\n",
                       static_cast<long long>(clock_ns),
                       static_cast<unsigned long long>(stats.epoch), stats.pending,
                       static_cast<unsigned long long>(stats.latency_ns),
                       static_cast<unsigned long long>(stats.reloads),
                       static_cast<unsigned long long>(stats.state_changes),
                       static_cast<unsigned long long>(stats.world_requests));
          std::fflush(stream_capture);
        }
      }
      bool hot = false, cool = false;
      if (headroom == headroom) {
        hot = headroom >= 0.95f;
        cool = headroom <= 0.75f;
      } else if (gpu_temperature == gpu_temperature) {
        hot = gpu_temperature >= REXCVAR_GET(android_thermal_guard_hot_c);
        cool = gpu_temperature <= REXCVAR_GET(android_thermal_guard_cool_c);
      }
      {
        if (REXCVAR_GET(android_thermal_guard) && (hot || cool || guard_saved_scale)) {
          if (!guard_saved_scale && hot) {
            guard_saved_scale = REXCVAR_GET(gta4_draw_distance_scale);
            const double lowered = std::max(0.5, guard_saved_scale * 0.7);
            rex::cvar::SetFlagByName("gta4_draw_distance_scale", std::to_string(lowered));
            __android_log_print(ANDROID_LOG_WARN, "LibertyRecomp",
                                "thermal-guard: headroom %.2f gpu %.1fC, draw distance %.2f -> %.2f",
                                headroom, gpu_temperature, guard_saved_scale, lowered);
          } else if (guard_saved_scale && cool) {
            rex::cvar::SetFlagByName("gta4_draw_distance_scale", std::to_string(guard_saved_scale));
            __android_log_print(ANDROID_LOG_WARN, "LibertyRecomp",
                                "thermal-guard: headroom %.2f gpu %.1fC, draw distance restored to %.2f",
                                headroom, gpu_temperature, guard_saved_scale);
            guard_saved_scale = 0.0;
          }
        } else if (guard_saved_scale && !REXCVAR_GET(android_thermal_guard)) {
          rex::cvar::SetFlagByName("gta4_draw_distance_scale", std::to_string(guard_saved_scale));
          guard_saved_scale = 0.0;
        }
      }
    }

    if (session) {
      const int64_t wanted = HintTargetNs(hint_fps);
      if (wanted != target_ns) {
        if (api.update_target(session, wanted) == 0) {
          target_ns = wanted;
        } else {
          ++hint_update_failures;
          api.close_session(session);
          session = nullptr;
          next_session_retry = now + std::chrono::seconds(retry.FailureSeconds());
          continue;
        }
      }
      // The frame's critical path is the busiest of the session's threads.
      int64_t work = 0;
      for (size_t i = 0; i < threads.size(); ++i) {
        const int64_t time = ThreadCpuNanoseconds(threads[i]);
        if (time >= 0 && thread_times[i] >= 0) work = std::max(work, time - thread_times[i]);
        thread_times[i] = time;
      }
      if (work > 0) {
        if (api.report_actual(session, work) != 0) {
          ++hint_report_failures;
          api.close_session(session);
          session = nullptr;
          next_session_retry = now + std::chrono::seconds(retry.FailureSeconds());
          continue;
        }
        reported_sum_ms += double(work) / 1e6;
        ++reported;
      }
    }

    if (now >= next_log) {
      next_log = now + std::chrono::seconds(10);
      std::string ids;
      for (pid_t tid : threads) ids += (ids.empty() ? "" : ",") + std::to_string(tid);
      __android_log_print(ANDROID_LOG_WARN, "LibertyRecomp",
                          "power: headroom=%.2f gpu=%.1fC hint=%s work=%.1fms/target %.1fms "
                          "threads=%s%s",
                          headroom, gpu_temperature, session ? "on" : "off",
                          reported ? reported_sum_ms / reported : 0.0, double(target_ns) / 1e6,
                          ids.c_str(), guard_saved_scale ? " guard=lowered" : "");
      reported_sum_ms = 0.0;
      reported = 0;
    }
  }
}

const bool g_power_started = [] {
  std::thread(PowerLoop).detach();
  return true;
}();

}  // namespace
