// Two doors, each counted by a thread of its own, and one sum.
#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <thread>
#include <vtr/telemetry/counters.hpp>

namespace telemetry = vtr::telemetry;

void to_screen(void*, std::string_view line) noexcept {
  std::fwrite(line.data(), 1, line.size(), stdout);
}

// guide: doors
struct door {
  std::uint64_t visitors = 0;
  std::uint64_t biggest_group = 0;

  void let_in(std::uint64_t group) {
    visitors += group;
    if (group > biggest_group)
      biggest_group = group;
  }
  [[nodiscard]] std::array<telemetry::metric, 2> numbers() const {
    return {telemetry::metric{"visitors", visitors},
            telemetry::peak("biggest_group", biggest_group)};
  }
};

int main() {
  door north;
  door south;
  {
    const std::jthread at_north([&] {
      for (const int group : {2, 3, 12})
        north.let_in(static_cast<std::uint64_t>(group));
    });
    const std::jthread at_south([&] {
      for (const int group : {1, 6})
        south.let_in(static_cast<std::uint64_t>(group));
    });
  } // both threads have ended here

  auto sum = north.numbers();
  if (!telemetry::accumulate(sum, south.numbers()))
    return 1; // the two lists do not have the same names
  telemetry::dump("doors", sum, to_screen, nullptr);
}
// guide: end
