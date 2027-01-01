// How many blocks of the pool a large value takes.
#include "world.hpp"

#include <cstdint>
#include <string>
#include <vtr/allocators/pool.hpp>

using namespace world;

namespace {

std::uint64_t blocks_taken() {
  const alloc::pool_stats now = alloc::default_pool::stats();
  return now.allocations + now.large;
}

} // namespace

TEST_CASE("memcached: a large value has one block of its size, and is read in few pieces") {
  run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = std::string(1024 * 1024, 'v')};
    CHECK(!co_await here.kept.get("warm"));
    // The frames of some reads, and a few blocks. A buffer that grew by a piece each time would
    // take 256 of them, and as many reads.
    const std::uint64_t before = blocks_taken();
    const auto got = co_await here.kept.get("a");
    CHECK(got);
    CHECK(blocks_taken() > before);
    CHECK(blocks_taken() - before < 256u);
  });
}
