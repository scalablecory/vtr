// Two doors, each counted by a thread of its own, and one sum.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vtr/telemetry/counters.hpp>

namespace telemetry = vtr::telemetry;

// guide: doors
struct door {
  std::uint64_t visitors = 0, biggest_group = 0;

  void let_in(std::uint64_t group) {
    visitors += group;
    biggest_group = std::max(biggest_group, group);
  }
  [[nodiscard]] std::array<telemetry::metric, 2> numbers() const {
    return {telemetry::counter("visitors", visitors),
            telemetry::peak("biggest_group", biggest_group)};
  }
};

int main() {
  door north, south;
  {
    const std::jthread at_north([&] {
      for (const auto group : {2u, 3u, 12u})
        north.let_in(group);
    });
    const std::jthread at_south([&] {
      for (const auto group : {1u, 6u})
        south.let_in(group);
    });
  } // both threads have ended here

  auto sum = north.numbers();
  if (!telemetry::accumulate(sum, south.numbers()))
    return 1; // the two lists do not have the same names
  std::string page;
  telemetry::text(page)("doors", sum);
  std::fputs(page.c_str(), stdout);
}
// guide: end
