#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace rex::ui::vulkan::onyx {

// Opt-in, owner-thread-only recording. Queue attempts and driver feedback
// deliberately use different time domains. A queue success is not scanout.
class PresentCapture {
 public:
  PresentCapture() {
    const char* enabled = std::getenv("LIBERTY_ONYX_CAPTURE");
    const char* home = std::getenv("HOME");
    if (!enabled || std::string(enabled) != "1" || !home || !*home) return;
    const std::string path = std::string(home) + "/onyx-present.csv";
    file_ = std::fopen(path.c_str(), "w");
    if (!file_) return;
    std::fputs("kind,epoch,serial,frame,fps,clock_ns,queue_host_ns,queue_call_ns\n", file_);
    std::fflush(file_);
  }
  ~PresentCapture() { Close(); }
  PresentCapture(const PresentCapture&) = delete;
  PresentCapture& operator=(const PresentCapture&) = delete;

  void Record(const char* kind, uint64_t epoch, uint64_t serial,
              uint32_t frame, uint32_t fps, uint64_t clock_ns,
              uint64_t queue_host_ns, uint64_t queue_call_ns) {
    if (!file_ || !serial || !clock_ns) return;
    const int result = std::fprintf(file_, "%s,%llu,%llu,%u,%u,%llu,%llu,%llu\n",
        kind, static_cast<unsigned long long>(epoch),
        static_cast<unsigned long long>(serial), static_cast<unsigned>(frame),
        static_cast<unsigned>(fps), static_cast<unsigned long long>(clock_ns),
        static_cast<unsigned long long>(queue_host_ns),
        static_cast<unsigned long long>(queue_call_ns));
    if (result < 0 || ++rows_ >= kMaximumRows) {
      Close();
    } else if (rows_ % 60 == 0 && std::fflush(file_) != 0) {
      Close();
    }
  }

 private:
  void Close() {
    if (file_) std::fclose(file_);
    file_ = nullptr;
  }
  static constexpr unsigned kMaximumRows = 72000;
  std::FILE* file_ = nullptr;
  unsigned rows_ = 0;
};

inline PresentCapture& Capture() {
  // Both callers are on the swapchain owner thread.
  static PresentCapture capture;
  return capture;
}

}  // namespace rex::ui::vulkan::onyx
