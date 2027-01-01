// drive: what a drive takes, it gives back, but for memory that a device may still write to.
#include "kit.hpp"

#include <vtr/allocators/pages.hpp>

using namespace drive_tests;

namespace {

constexpr std::string_view ours = "/station-7.csv";

// What an open drive holds: 4 KB of sectors, exFAT's table of letters, and a page.
constexpr std::size_t volume_pages = kit::is_exfat ? 4 : 2;

// The pages that the whole program holds now.
std::size_t held() { return alloc::system_pages_gauge().held; }

// A reader that refuses a request without a card with `closed`, as sd::card and msc::disk do: the
// request's memory never got to the controller.
struct telling_slot : slot {
  telling_slot() { no_card = io::error::closed; }
  [[nodiscard]] bool ready() const noexcept { return geometry().block_count != 0; }
};

card marked_with_ours() {
  card one(4096);
  slot in;
  in.put(one);
  test_drive on(in, {.ours = ours});
  REQUIRE(run(in, on.erase_and_format()).ok());
  REQUIRE(run(in, on.open()).ok());
  REQUIRE(run(in, on.append(ours, "one\n")).ok());
  return card(one.bytes());
}

} // namespace

TEST_CASE("a closed drive holds no pages, however it was closed") {
  card one = marked_with_ours();
  slot in;
  in.put(one);
  test_drive on(in, {.ours = ours});
  REQUIRE(run(in, on.append(ours, "two\n")).ok());
  const std::size_t before = held();
  REQUIRE(run(in, on.open()).ok());
  CHECK_EQ(held() - before, volume_pages);
  REQUIRE(run(in, on.close()).ok());
  CHECK_EQ(held(), before);
  REQUIRE(run(in, on.open()).ok());
  on.forget();
  CHECK_EQ(held(), before);
  REQUIRE(run(in, on.open()).ok());
  in.put(nullptr);
  CHECK(!run(in, on.append(ours, "three\n")).ok());
  CHECK_EQ(held(), before);
  in.put(one);
  {
    test_drive other(in, {.ours = ours});
    REQUIRE(run(in, other.open()).ok());
  }
  CHECK_EQ(held(), before);
}

TEST_CASE("a device that shut down may write to its last buffer: that memory is not given back") {
  card one = marked_with_ours();
  slot in;
  in.put(one);
  std::size_t before = 0;
  {
    test_drive on(in, {.ours = ours});
    REQUIRE(run(in, on.append(ours, "two\n")).ok());
    before = held();
    REQUIRE(run(in, on.open()).ok());
    in.fail_at = 1;
    in.fail_count = 1000;
    in.code = io::error::closed;
    const auto lost = run(in, on.append(ours, "three\n"));
    CHECK(lost.is(drive::error::no_medium));
    CHECK(!on.is_open());
    CHECK_EQ(held() - before, volume_pages);
    in.fail_at = 0;
  }
  CHECK_EQ(held() - before, volume_pages); // for good
}

TEST_CASE("a reader that says `closed` because no card is in it holds no memory") {
  card one = marked_with_ours();
  telling_slot in;
  in.put(one);
  kit::drive<telling_slot> on(in, {.ours = ours});
  REQUIRE(run(in, on.append(ours, "two\n")).ok());
  const std::size_t before = held();
  for (int i = 0; i < 5; ++i) {
    in.put(one);
    REQUIRE(run(in, on.open()).ok());
    in.put(nullptr);
    CHECK(!run(in, on.append(ours, "three\n")).ok());
    CHECK_EQ(held(), before);
  }
  // With the card in its place, `closed` is said by a controller that shut down.
  in.put(one);
  REQUIRE(run(in, on.open()).ok());
  in.fail_at = 1;
  in.fail_count = 1000;
  in.code = io::error::closed;
  CHECK(!run(in, on.append(ours, "three\n")).ok());
  CHECK_EQ(held() - before, volume_pages);
}

TEST_CASE(
    "memory that a shut-down device may write to is not used again, and costs no more later") {
  card one = marked_with_ours();
  slot in;
  in.put(one);
  test_drive on(in, {.ours = ours});
  REQUIRE(run(in, on.append(ours, "two\n")).ok());
  const std::size_t before = held();
  REQUIRE(run(in, on.open()).ok());
  in.fail_at = 1;
  in.fail_count = 1000;
  in.code = io::error::closed;
  CHECK(!run(in, on.append(ours, "three\n")).ok());
  CHECK_EQ(held() - before, volume_pages);
  // The device stays shut: the next call takes other memory, and those after it the same.
  for (int i = 0; i < 5; ++i) {
    CHECK(run(in, on.append(ours, "three\n")).is(drive::error::no_medium));
    CHECK_EQ(held() - before, 2 * volume_pages);
  }
  // It works again, and the first call that ends without `closed` gives back what it took.
  in.fail_at = 0;
  for (int i = 0; i < 3; ++i) {
    REQUIRE(run(in, on.append(ours, "three\n")).ok());
    CHECK_EQ(held() - before, 2 * volume_pages);
  }
}
