// Reads the numbers of a door while its thread goes on counting.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>
#include <thread>
#include <vtr/telemetry/counters.hpp>

namespace telemetry = vtr::telemetry;

// guide: live
// On a cache line of its own, so that two doors do not slow each other down.
class alignas(64) door {
public:
  // Only the door's own thread calls this, so loading and storing is enough.
  void let_in(std::uint64_t group) {
    visitors_.store(visitors_.load(relaxed) + group, relaxed);
    if (group > biggest_group_.load(relaxed))
      biggest_group_.store(group, relaxed);
  }
  // Any thread may call this, at any time.
  void report(auto& emit) const {
    const telemetry::metric numbers[] = {
        {"visitors", visitors_.load(relaxed)},
        telemetry::peak("biggest_group", biggest_group_.load(relaxed))};
    emit("door", numbers);
  }

private:
  static constexpr auto relaxed = std::memory_order_relaxed;
  std::atomic<std::uint64_t> visitors_ = 0;
  std::atomic<std::uint64_t> biggest_group_ = 0;
};
// guide: end

int main() {
  door north;
  std::uint64_t seen = 0;
  bool fell = false; // a counter must only grow
  auto look = [&](std::string_view, std::span<const telemetry::metric> numbers) {
    fell = fell || numbers[0].value < seen;
    seen = numbers[0].value;
  };

  std::atomic<bool> open = true;
  {
    const std::jthread at_north([&] {
      for (std::uint64_t i = 0; i < 100'000; ++i)
        north.let_in(1 + i % 4);
      open = false;
    });
    while (open)
      north.report(look);
  }
  north.report(look);
  std::printf("visitors: %d, and the number never fell: %s\n", static_cast<int>(seen),
              fell ? "no" : "yes");
}
