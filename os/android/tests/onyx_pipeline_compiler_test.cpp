#include "native_pipeline_compiler.h"
#include <cassert>
#include <chrono>
#include <future>
#include <functional>
#include <iostream>
#include <mutex>
#include <vector>

using Compiler = rex::graphics::gta4_native::NativePipelineCompiler<int, int, std::hash<int>>;
using namespace std::chrono_literals;

int main() {
  {
    Compiler compiler(3);
    std::promise<void> started, release;
    auto gate = release.get_future().share();
    assert(compiler.Enqueue(1, [&] { started.set_value(); gate.wait(); return 11; }));
    assert(started.get_future().wait_for(5s) == std::future_status::ready);
    assert(compiler.Enqueue(2, [] { return 22; }));
    assert(compiler.HasRoomForLookahead());
    assert(compiler.Enqueue(3, [] { return 33; }, true));
    assert(!compiler.HasRoomForLookahead());
    assert(compiler.Enqueue(4, [] { return 44; }, true));
    assert(!compiler.Contains(2));
    assert(compiler.Contains(3) && compiler.Contains(4));
    assert(!compiler.Enqueue(5, [] { return 55; }, true));
    release.set_value();
    auto demanded = std::async(std::launch::async, [&] { return compiler.Take(3, true); });
    assert(demanded.wait_for(5s) == std::future_status::ready);
    assert(demanded.get().value() == 33);
    assert(compiler.Take(4, true).value() == 44);
    assert(compiler.Take(1, true).value() == 11);
  }
  {
    Compiler compiler(3);
    std::promise<void> started, release;
    auto gate = release.get_future().share();
    std::vector<int> order;
    std::mutex order_mutex;
    auto record = [&](int key) {
      std::lock_guard lock(order_mutex);
      order.push_back(key);
      return key;
    };
    assert(compiler.Enqueue(1, [&] { started.set_value(); gate.wait(); return 1; }));
    assert(started.get_future().wait_for(5s) == std::future_status::ready);
    assert(compiler.Enqueue(2, [&] { return record(2); }));
    assert(compiler.Enqueue(3, [&] { return record(3); }));
    assert(compiler.Enqueue(3, [] { return 999; }, true));
    release.set_value();
    compiler.WaitUntilIdle();
    assert((order == std::vector<int>{3, 2}));
    assert(compiler.Take(3, false).value() == 3);
    assert(compiler.Take(2, false).value() == 2);
    assert(compiler.Take(1, false).value() == 1);
  }
  std::cout << "Onyx pipeline admission regression PASS\n";
}
