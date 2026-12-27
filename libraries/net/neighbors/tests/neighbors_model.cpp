// What a program sees of random networks is what a simple model of them says (neighbors_model.hpp):
// with every limit, when memory is refused, and when it looks late.
#include "neighbors_model.hpp"

#include <cstdint>
#include <cstdio>
#include <vtr/testing/testing.hpp>

using neighbors_model::options;
using neighbors_model::world;

namespace {

// Networks of 25 steps. The first that goes wrong is printed, for its log.
void run_networks(const options& how, std::uint64_t first, int networks) {
  long told = 0, excused = 0;
  for (std::uint64_t seed = first; seed < first + static_cast<unsigned>(networks); ++seed) {
    world w(seed, how);
    for (int i = 0; i < 25 && w.fault.empty(); ++i)
      w.step();
    told += w.news;
    excused += w.excused;
    if (!w.fault.empty()) {
      std::printf("seed %llu:\n", static_cast<unsigned long long>(seed));
      for (const auto& line : w.log)
        std::printf("  %s\n", line.c_str());
    }
    REQUIRE(w.fault.empty());
  }
  CHECK(told > networks * 5L); // something happened in them
  // A device that was refused memory may be gone for a while: in one of 1,000 steps at most.
  CHECK(excused <= (how.refuses ? networks * 25L / 1000 + 3 : 0));
}

} // namespace

TEST_CASE("model: without a limit the program sees each service once, by its best way") {
  run_networks({}, 1, 150);
}
TEST_CASE("model: with a limit it sees as many, and none that it knows loses to a newcomer") {
  for (const std::uint32_t most : {1u, 2u, 3u})
    run_networks({.most = most}, 1000 * most, 150);
}
TEST_CASE("model: memory that is refused is asked for again, with a limit and without one") {
  run_networks({.refuses = true}, 5000, 100);
  for (const std::uint32_t most : {1u, 2u})
    run_networks({.most = most, .refuses = true}, 5000 + 1000 * most, 100);
}
TEST_CASE("model: a program that looks late sees the same") {
  run_networks({.slow = true}, 9000, 80);
  run_networks({.most = 2, .slow = true}, 9500, 80);
}
