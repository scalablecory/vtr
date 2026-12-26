// What AddressSanitizer sees of the default pool's free blocks (detail/free_block.hpp): each
// is poisoned from its free until it is taken again, whichever way it goes in between, and a
// chunk that goes back is not. In other builds nothing is hidden, and the same cases run. The
// pages are the chunked heap's (VTR_ALLOC_SANITIZERS_TAKE_NEW=0), whose memory nothing but
// the pool makes readable again.
#include <vtr/allocators/detail/free_block.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstddef>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using vtr::alloc::default_pool;
using vtr::alloc::pages;
using vtr::alloc::pool_detail::hides_free_blocks;

#ifdef VTR_ALLOC_POISONS_
extern "C" int __asan_address_is_poisoned(const volatile void* at); // the compiler's own
#endif

namespace {

bool hidden([[maybe_unused]] const void* block, [[maybe_unused]] std::size_t at) {
#ifdef VTR_ALLOC_POISONS_
  return __asan_address_is_poisoned(static_cast<const char*>(block) + at) != 0;
#else
  return false;
#endif
}
// Whether any of the `bytes` is hidden.
bool any_hidden(const void* block, std::size_t bytes) {
  for (std::size_t at = 0; at < bytes; ++at)
    if (hidden(block, at))
      return true;
  return false;
}

// Whether `call` ends its process with AddressSanitizer's report.
bool reported(void (*call)(void*)) {
  const auto end = vtr::testing::run_in_child(call, nullptr, true);
  return end.text.find("use-after-poison") != std::string::npos;
}

} // namespace

TEST_CASE("poison: a freed block is hidden from its first byte to its last, until it is taken") {
  constexpr std::size_t size = 256;
  void* const before = default_pool::allocate(size);
  void* const block = default_pool::allocate(size);
  void* const after = default_pool::allocate(size);
  REQUIRE(before && block && after);
  CHECK(!any_hidden(block, size));
  default_pool::deallocate(block, size);
  for (const std::size_t at : {std::size_t{0}, std::size_t{8}, size / 2, size - 1})
    CHECK(hidden(block, at) == hides_free_blocks);
  CHECK(!any_hidden(before, size));
  CHECK(!any_hidden(after, size));
  void* const again = default_pool::allocate(size);
  CHECK(again == block);
  CHECK(!any_hidden(again, size));
  default_pool::deallocate(again, size);
  default_pool::deallocate(before, size);
  default_pool::deallocate(after, size);
}

TEST_CASE("poison: a block freed on another thread is hidden there, and shown when it is taken") {
  constexpr std::size_t size = 512;
  void* const block = default_pool::allocate(size);
  REQUIRE(block);
  std::thread([block] { default_pool::deallocate(block, size); }).join();
  // The owner has still to read where the block belongs, in its first two words.
  CHECK(hidden(block, 2 * sizeof(void*)) == hides_free_blocks);
  CHECK(hidden(block, size - 1) == hides_free_blocks);
  CHECK_EQ(default_pool::collect(), 1u);
  CHECK(hidden(block, 0) == hides_free_blocks);
  void* const again = default_pool::allocate(size);
  CHECK(again == block);
  CHECK(!any_hidden(again, size));

  // The same, merged by the allocation itself.
  std::thread([block] { default_pool::deallocate(block, size); }).join();
  CHECK(default_pool::allocate(size) == block);
  CHECK(!any_hidden(block, size));
  default_pool::deallocate(block, size);
}

TEST_CASE("poison: blocks sorted by chunk are shown when they are taken, and chunks when they go") {
  constexpr std::size_t size = 256;
  constexpr std::size_t count = 24000; // half of them is above what is listed unsorted
  std::vector<void*> blocks(count);
  for (void*& block : blocks) {
    block = default_pool::allocate(size);
    REQUIRE(block);
  }
  const auto before = default_pool::chunks();
  // Every other one, so that no chunk is empty and those that are sorted stay.
  for (std::size_t i = 0; i < count; i += 2)
    default_pool::deallocate(blocks[i], size);
  CHECK(default_pool::chunks().steps > before.steps);
  std::size_t still_hidden = 0;
  for (std::size_t i = 0; i < count; i += 2) {
    blocks[i] = default_pool::allocate(size);
    REQUIRE(blocks[i]);
    still_hidden += any_hidden(blocks[i], size);
  }
  CHECK_EQ(still_hidden, 0u);

  for (void* const block : blocks)
    default_pool::deallocate(block, size);
  CHECK(default_pool::chunks().given_back > before.given_back);
  // What the chunks gave back is anybody's now.
  constexpr std::size_t large = 1 << 20;
  std::vector<void*> runs(8);
  for (void*& run : runs) {
    run = pages::allocate(large);
    REQUIRE(run);
    still_hidden += any_hidden(run, large);
  }
  CHECK_EQ(still_hidden, 0u);
  for (void* const run : runs)
    pages::deallocate(run, large);
}

TEST_CASE("poison: reading a freed block, and freeing one twice, is reported") {
  CHECK(reported([](void*) {
          auto* const block = static_cast<volatile char*>(default_pool::allocate(100));
          default_pool::deallocate(const_cast<char*>(block), 100);
          (void)block[50];
        }) == hides_free_blocks);
  if (!hides_free_blocks)
    return; // elsewhere the second free would break the pool
  CHECK(reported([](void*) {
    void* const block = default_pool::allocate(100);
    default_pool::deallocate(block, 100);
    default_pool::deallocate(block, 100);
  }));
}
