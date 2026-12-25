// kept: a call for which there is no memory says so, writes nothing, and works later.
#include "fixture.hpp"

#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace kept_tests;

TEST_CASE("kept: without a page for a call there is no_buffer_space, and nothing is written") {
  chip c;
  auto kept = c.place<std::uint32_t>();
  // The first calls give the pool the frames that the later ones take from it.
  REQUIRE(c.run(kept.save(7)).kind == thrown::none);
  REQUIRE(c.run(kept.claim()).kind == thrown::none);
  REQUIRE(c.run(kept.save(8)).kind == thrown::none);
  const auto changes = c.changes();

  std::vector<void*> pages;
  pages.reserve(refused_frames::chunks * refused_frames::chunk / alloc::page_bytes);
  while (void* page = alloc::pages::allocate(alloc::page_bytes))
    pages.push_back(page);
  CHECK(c.run(kept.save(9)).kind == thrown::out_of_space);
  CHECK(c.run(kept.load()).kind == thrown::out_of_space);
  CHECK(c.run(kept.claim()).kind == thrown::out_of_space);
  CHECK_EQ(c.changes(), changes);
  for (void* page : pages)
    alloc::pages::deallocate(page, alloc::page_bytes);

  CHECK_EQ(c.run(kept.load_or(0)).value, 8u);
  CHECK(c.run(kept.save(9)).kind == thrown::none);
  CHECK_EQ(c.run(kept.load_or(0)).value, 9u);
}
