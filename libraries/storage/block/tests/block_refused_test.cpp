// block::write and read when memory is short: a smaller buffer, down to a block, and without one
// no_buffer_space and nothing written.
#include "simple.hpp"

#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/block/read_write.hpp>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace block_tests;

TEST_CASE("block::write and read: with little memory the pieces are smaller, and without any "
          "nothing is written") {
  constexpr std::size_t bytes = 64 * 1024;
  std::vector<std::byte> media(bytes), cache(bytes), log(4 * bytes);
  block::memory_device<> disk({}, media, cache, log);
  std::vector<std::byte> wanted = pattern(bytes, 3), back(bytes);
  // The first calls give the pool the frames that the later ones take from it.
  REQUIRE(run(disk, block::write(disk, 0, wanted)).good());
  REQUIRE(run(disk, block::read(disk, 0, back)).good());
  CHECK_EQ(disk.stats().writes, 1u);
  CHECK_EQ(disk.stats().reads, 1u);

  // All of it, in every size: a page is not cut out of a piece that was kept for later.
  std::vector<std::pair<void*, std::size_t>> pages;
  pages.reserve(refused_frames::chunks * refused_frames::chunk / alloc::page_bytes);
  for (std::size_t size = bytes; size >= alloc::page_bytes; size /= 2)
    while (void* piece = alloc::pages::allocate(size))
      pages.emplace_back(piece, size);
  REQUIRE(pages.back().second == alloc::page_bytes);

  wanted = pattern(bytes, 4);
  CHECK(
      run(disk, block::write(disk, 0, wanted)).threw(thrown::out_of_space, errc::no_buffer_space));
  CHECK(run(disk, block::read(disk, 0, back)).threw(thrown::out_of_space, errc::no_buffer_space));
  CHECK_EQ(disk.stats().writes, 1u);
  CHECK_EQ(disk.stats().reads, 1u);

  // One page: eight blocks at a time.
  alloc::pages::deallocate(pages.back().first, alloc::page_bytes);
  pages.pop_back();
  REQUIRE(run(disk, block::write(disk, 0, wanted)).good());
  REQUIRE(run(disk, block::read(disk, 0, back)).good());
  CHECK(back == wanted);
  CHECK_EQ(disk.stats().writes, 1u + bytes / alloc::page_bytes);
  CHECK_EQ(disk.stats().reads, 1u + bytes / alloc::page_bytes);

  for (const auto& [piece, size] : pages)
    alloc::pages::deallocate(piece, size);
}
