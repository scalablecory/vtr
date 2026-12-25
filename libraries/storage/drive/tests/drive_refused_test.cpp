// drive: a call for which there are no pages says so, writes nothing, and works later; and what a
// drive takes, it gives back.
#include "fixture.hpp"

#include <vtr/allocators/testing/refused_frames.hpp>

using namespace drive_tests;

namespace {

constexpr std::string_view ours = "/station-7.csv";

// All of the pages, but for a run of two when `volume` and one page when `bitmap`: what a drive
// takes for its volume, and for the bitmap of a repair. A freed run is not divided (pages.hpp).
class all_pages {
public:
  explicit all_pages(bool volume = false, bool bitmap = false) {
    for (const std::size_t pages : {2, 1})
      while (void* run = alloc::pages::allocate(pages * alloc::page_bytes))
        taken_[pages - 1].push_back(run);
    if (volume)
      give(2);
    if (bitmap)
      give(1);
  }
  all_pages(const all_pages&) = delete;
  all_pages& operator=(const all_pages&) = delete;
  ~all_pages() {
    for (const std::size_t pages : {2, 1})
      while (!taken_[pages - 1].empty())
        give(pages);
  }
  [[nodiscard]] std::size_t count() const { return taken_[0].size() + 2 * taken_[1].size(); }

private:
  void give(std::size_t pages) {
    alloc::pages::deallocate(taken_[pages - 1].back(), pages * alloc::page_bytes);
    taken_[pages - 1].pop_back();
  }
  std::vector<void*> taken_[2];
};

template <class Kit>
card marked_with_ours() {
  card one(4096);
  slot in;
  in.put(one);
  typename Kit::template drive<slot> on(in, {.ours = ours});
  REQUIRE(run(in, on.erase_and_format()).ok());
  REQUIRE(run(in, on.open()).ok());
  REQUIRE(run(in, on.append(ours, "one\n")).ok());
  return card(one.bytes());
}

} // namespace

TEST_CASE("without pages a call throws no_buffer_space, and nothing is written") {
  card one = marked_with_ours<fat_kit>();
  // The first run gives the pool the frames that the later ones take from it.
  {
    card copy(one.bytes());
    slot in;
    in.put(copy);
    fat::drive on(in, {.ours = ours});
    REQUIRE(run(in, on.append(ours, "two\n")).ok());
    REQUIRE(run(in, on.append(ours, "two\n")).ok());
  }
  slot in;
  in.put(one);
  fat::drive on(in, {.ours = ours});
  for (const bool volume : {false, true})
    for (const bool bitmap : {false, true}) {
      const all_pages held(volume, bitmap);
      const auto got = run(in, on.append(ours, "two\n"));
      if (volume && bitmap) {
        CHECK(got.ok());
        continue;
      }
      CHECK(got.kind == thrown::out_of_space);
      CHECK(got.code == errc::no_buffer_space);
      CHECK(!on.is_open());
      CHECK_EQ(in.changes(), 0u);
    }
  CHECK(loaded<fat_kit>(one, ours) == "one\ntwo\n");
}

TEST_CASE("a closed drive holds no pages, however it was closed") {
  card one = marked_with_ours<fat_kit>();
  const auto left = [] { return all_pages().count(); };
  slot in;
  in.put(one);
  fat::drive on(in, {.ours = ours});
  REQUIRE(run(in, on.append(ours, "two\n")).ok());
  const std::size_t all = left();
  REQUIRE(run(in, on.open()).ok());
  const std::size_t open = left();
  CHECK_EQ(all - open, 2u); // 4 KB for the volume, and a page
  REQUIRE(run(in, on.close()).ok());
  CHECK_EQ(left(), all);
  REQUIRE(run(in, on.open()).ok());
  on.forget();
  CHECK_EQ(left(), all);
  REQUIRE(run(in, on.open()).ok());
  in.put(nullptr);
  CHECK(!run(in, on.append(ours, "three\n")).ok());
  CHECK_EQ(left(), all);
  in.put(one);
  {
    fat::drive other(in, {.ours = ours});
    REQUIRE(run(in, other.open()).ok());
  }
  CHECK_EQ(left(), all);
}

TEST_CASE("a device that shut down may write to its last buffer: that memory is not given back") {
  card one = marked_with_ours<fat_kit>();
  const auto left = [] { return all_pages().count(); };
  slot in;
  in.put(one);
  std::size_t all = 0;
  {
    fat::drive on(in, {.ours = ours});
    REQUIRE(run(in, on.append(ours, "two\n")).ok());
    all = left();
    REQUIRE(run(in, on.open()).ok());
    in.fail_at = 1;
    in.fail_count = 1000;
    in.code = io::error::closed;
    const auto lost = run(in, on.append(ours, "three\n"));
    CHECK(lost.is(drive::error::no_medium));
    CHECK(!on.is_open());
    CHECK_EQ(all - left(), 2u);
    in.fail_at = 0;
  }
  CHECK_EQ(all - left(), 2u); // for good
}

TEST_CASE(
    "memory that a shut-down device may write to is not used again, and costs no more later") {
  card one = marked_with_ours<fat_kit>();
  const auto left = [] { return all_pages().count(); };
  slot in;
  in.put(one);
  fat::drive on(in, {.ours = ours});
  REQUIRE(run(in, on.append(ours, "two\n")).ok());
  const std::size_t all = left();
  REQUIRE(run(in, on.open()).ok());
  in.fail_at = 1;
  in.fail_count = 1000;
  in.code = io::error::closed;
  CHECK(!run(in, on.append(ours, "three\n")).ok());
  CHECK_EQ(all - left(), 2u);
  // The device stays shut: the next call takes other memory, and those after it the same.
  for (int i = 0; i < 5; ++i) {
    CHECK(run(in, on.append(ours, "three\n")).is(drive::error::no_medium));
    CHECK_EQ(all - left(), 4u);
  }
  // It works again, and the first call that ends without `closed` gives back what it took.
  in.fail_at = 0;
  for (int i = 0; i < 3; ++i) {
    REQUIRE(run(in, on.append(ours, "three\n")).ok());
    CHECK_EQ(all - left(), 4u);
  }
}
