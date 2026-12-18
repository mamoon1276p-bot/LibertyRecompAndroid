#pragma once

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rex::graphics::gta4_native {

// One compiler, with bounded admission including unconsumed results. Callers
// publish results on their owner thread. Stop joins the active driver call;
// shader modules, layouts, caches and the device must outlive this object.
template <typename Key, typename Result, typename Hash>
class NativePipelineCompiler {
 public:
  using Compile = std::function<Result()>;
  explicit NativePipelineCompiler(size_t capacity, std::function<void()> idle = {})
      : capacity_(std::max<size_t>(capacity, 1)), idle_(std::move(idle)),
        thread_([this] { Run(); }) {}
  ~NativePipelineCompiler() { Stop(); }
  NativePipelineCompiler(const NativePipelineCompiler&) = delete;
  NativePipelineCompiler& operator=(const NativePipelineCompiler&) = delete;

  bool Enqueue(const Key& key, Compile compile, bool demanded = false) {
    std::lock_guard lock(mutex_);
    if (stopping_) {
      return false;
    }
    if (const auto found = jobs_.find(key); found != jobs_.end()) {
      if (demanded) {
        found->second->demanded = true;
        PromoteLocked(key);
      }
      return true;
    }
    if (jobs_.size() >= capacity_) {
      if (!demanded || queue_.empty()) {
        return false;
      }
      // Never evict a demanded or claimed job: its caller may already be
      // waiting. Only unstarted speculative recipes are discardable.
      const auto victim = std::find_if(queue_.rbegin(), queue_.rend(), [&](const Key& queued) {
        const auto& job = jobs_.at(queued);
        return !job->demanded && !job->claimed;
      });
      if (victim == queue_.rend()) return false;
      jobs_.erase(*victim);
      queue_.erase(std::prev(victim.base()));
    }
    auto job = std::make_shared<Job>();
    job->compile = std::move(compile);
    job->demanded = demanded;
    jobs_.emplace(key, job);
    if (demanded) {
      queue_.push_front(key);
    } else {
      queue_.push_back(key);
    }
    changed_.notify_all();
    return true;
  }

  // Demand promotes an existing speculative job, preserving exact deduplication.
  // No renderer state or Vulkan lifetime is changed while waiting.
  std::optional<Result> Take(const Key& key, bool wait) {
    std::unique_lock lock(mutex_);
    const auto found = jobs_.find(key);
    if (found == jobs_.end()) {
      return std::nullopt;
    }
    const auto job = found->second;
    if (job->claimed) return std::nullopt;
    if (wait && !job->result) {
      job->claimed = true;
      job->demanded = true;
      PromoteLocked(key);
      changed_.wait(lock, [&] { return job->result.has_value() || stopping_; });
      job->claimed = false;
    }
    if (!job->result) {
      return std::nullopt;
    }
    Result result = std::move(*job->result);
    jobs_.erase(key);
    return result;
  }

  std::vector<std::pair<Key, Result>> TakeCompleted() {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<Key, Result>> completed;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
      if (it->second->result && !it->second->claimed) {
        completed.emplace_back(it->first, std::move(*it->second->result));
        it = jobs_.erase(it);
      } else {
        ++it;
      }
    }
    return completed;
  }

  // Snapshot for optional lookahead only. Enqueue still owns hard admission.
  bool HasRoomForLookahead() const {
    std::lock_guard lock(mutex_);
    return !stopping_ && jobs_.size() < std::min<size_t>(capacity_, 8);
  }
  bool Contains(const Key& key) const {
    std::lock_guard lock(mutex_);
    return jobs_.contains(key);
  }
  void WaitUntilIdle() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return !active_ && queue_.empty(); });
  }
  void Stop() {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
      queue_.clear();
      changed_.notify_all();
    }
    if (thread_.joinable()) {
      thread_.join();
    }
  }

 private:
  struct Job {
    Compile compile;
    std::optional<Result> result;
    bool demanded = false;
    bool claimed = false;
  };

  void PromoteLocked(const Key& key) {
    const auto queued = std::find(queue_.begin(), queue_.end(), key);
    if (queued != queue_.end() && queued != queue_.begin()) {
      queue_.erase(queued);
      queue_.push_front(key);
    }
    changed_.notify_all();
  }

  void Run() {
    std::unique_lock lock(mutex_);
    for (;;) {
      changed_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
      if (stopping_) {
        return;
      }
      const Key key = queue_.front();
      queue_.pop_front();
      const auto job = jobs_.at(key);
      active_ = true;
      lock.unlock();
      Result result{};
      try {
        result = job->compile();
      } catch (...) {
        // Allocation/cache I/O failure is an unsuccessful job, never process
        // termination on a background thread. The owner retains exact fallback.
      }
      lock.lock();
      job->result = std::move(result);
      job->compile = {};
      active_ = false;
      changed_.notify_all();
      if (!stopping_ && queue_.empty() && idle_) {
        active_ = true;
        lock.unlock();
        try {
          idle_();
        } catch (...) {
        }
        lock.lock();
        active_ = false;
        changed_.notify_all();
      }
    }
  }

  const size_t capacity_;
  std::function<void()> idle_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  bool stopping_ = false;
  bool active_ = false;
  std::deque<Key> queue_;
  std::unordered_map<Key, std::shared_ptr<Job>, Hash> jobs_;
  std::thread thread_;
};

}  // namespace rex::graphics::gta4_native
