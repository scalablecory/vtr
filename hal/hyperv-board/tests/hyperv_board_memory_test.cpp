// What a board's off() takes from the default pool when it listens already.
#include <cstdint>
#include <vtr/allocators/pool.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net_config/testing/with_cores.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace hv = vtr::hyperv;

namespace {

std::uint64_t blocks_taken() {
  const auto stats = alloc::default_pool::stats();
  return stats.allocations + stats.large;
}

} // namespace

TEST_CASE("board: off() that listens already takes no memory") {
  net::testing::office office;
  hv::testing::board board(office);
  const std::uint64_t before = blocks_taken();
  (void)board.off();
  const std::uint64_t first = blocks_taken();
  CHECK(first > before); // its coroutine is counted
  (void)board.off();
  CHECK_EQ(blocks_taken(), first);
}
