// block: the simulated device as a test double for code that must survive power loss.
// Writes one block and flushes it, writes another without a flush, cuts the power, and
// shows that the flushed block survived while the other is whatever the fault chose.
#include <cstdio>
#include <cstring>
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>

using namespace vtr;

namespace {
alignas(64) std::byte media[64 * 512], cache[64 * 512], log_bytes[16 * 512];
alignas(64) std::byte buf_a[512], buf_b[512];

// A failed write or flush throws (io_failure, decision 0096); canceled is a value.
task<void> writes(block::memory_device<>& d, bool& ok) {
  std::memset(buf_a, 0xaa, sizeof buf_a);
  std::memset(buf_b, 0xbb, sizeof buf_b);
  lease a = lease::borrow(buf_a);
  a.commit(512);
  auto w1 = co_await d.write_blocks(1, std::move(a));
  auto f = co_await d.flush();
  lease b = lease::borrow(buf_b);
  b.commit(512);
  auto w2 = co_await d.write_blocks(2, std::move(b));
  ok = w1.status && f && w2.status;
}
task<void> workload(block::memory_device<>& d, bool& ok) {
  const char* failed = nullptr; // what() is a static string: it outlives the handler
  try {
    co_await writes(d, ok);
  } catch (const vtr::failure& e) {
    failed = e.what();
  }
  if (failed != nullptr) {
    std::printf("the device failed: %s\n", failed);
    ok = false;
  }
}
} // namespace

int main() {
  block::memory_device<> dev({}, media, cache, log_bytes);
  bool ok = false;
  start_detached(workload(dev, ok));
  while (dev.poll()) {
  }
  if (!ok)
    return 1;
  dev.power_cut({.seed = 2});
  dev.power_on();
  const bool flushed_kept = std::to_integer<int>(dev.media()[512]) == 0xaa;
  const bool other_kept = std::to_integer<int>(dev.media()[1024]) == 0xbb;
  std::printf("after a power cut: flushed block %s, unflushed block %s (%llu kept, %llu lost, "
              "%llu torn)\n",
              flushed_kept ? "kept" : "LOST", other_kept ? "kept" : "not kept",
              static_cast<unsigned long long>(dev.stats().writes_kept),
              static_cast<unsigned long long>(dev.stats().writes_lost),
              static_cast<unsigned long long>(dev.stats().writes_torn));
  return flushed_kept ? 0 : 1;
}
