// pi::screen: the picture that the firmware makes, in its own order of colors and with its own
// length of a line, each way in which there is none, and what a start leaves to the others who ask
// the firmware.
#include "bench.hpp"

#include <array>
#include <cstddef>
#include <new>
#include <optional>
#include <vtr/coro/detached.hpp>
#include <vtr/raspberry_pi/computer.hpp>
#include <vtr/raspberry_pi/screen.hpp>
#include <vtr/raspberry_pi/text_screen.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/text_grid/grid.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using bcm2835::fb_error;
using time::milliseconds;

namespace {

struct wall {
  sim::world world{};
  sim_chip chip{world};
  sim_chip::computer_type computer{chip};
  pi::screen<640, 360> screen{computer};

  ended start() {
    return end_of([this] { screen.start(); });
  }
  // The byte at `channel` of a dot.
  [[nodiscard]] unsigned byte(std::uint32_t x, std::uint32_t y, unsigned channel) const {
    const std::size_t line = chip.firmware.pitch();
    return static_cast<unsigned>(chip.picture()[y * line + std::size_t{x} * 4 + channel]);
  }
};

} // namespace

TEST_CASE("pi screen: a picture for a text grid, which draws all of it") {
  wall one;
  CHECK(!one.screen.view().valid());
  CHECK_EQ(one.start().words, "");
  const auto& view = one.screen.view();
  REQUIRE(view.valid());
  CHECK_EQ(view.width, 640u);
  CHECK_EQ(view.height, 360u);
  CHECK_EQ(view.stride, 640u);
  CHECK_EQ(one.chip.picture_at, 0x3c10'0000u);
  CHECK_EQ(one.screen.cells, 80u * 22);
  CHECK_EQ(one.screen.cells, text_grid::cells_needed(view));
  std::array<text_grid::cell, pi::screen<640, 360>::cells> cells;
  text_grid::grid page(view, cells);
  page.status("", {text_grid::color::white, text_grid::color::red});
  page.paint();
  CHECK(one.byte(0, 5, 0) > 100);
  CHECK_EQ(one.byte(0, 5, 2), one.byte(0, 5, 1));
  CHECK_EQ(one.chip.mailbox.s.faults(), 0u);
}

TEST_CASE("pi text screen: its page is there from its start on, and each start begins a new one") {
  sim::world world;
  sim_chip chip(world);
  sim_chip::computer_type computer(chip);
  pi::text_screen<640, 360> screen(computer);
  const auto [ended, why] = vtr::testing::panics_with([&] { (void)screen.page(); });
  CHECK(ended);
  CHECK(why.contains("before start()"));
  screen.start();
  text_grid::grid& page = screen.page();
  const auto painted = [&] { // the first dot of a letter that has one in its corner
    page.paint();
    return page.at(1, 0).glyph != 0;
  };
  CHECK(!painted());
  page.write("T", {text_grid::color::white});
  CHECK(painted());
  CHECK_EQ(page.view().width, 640u);
  screen.start();
  CHECK(&screen.page() == &page);
  CHECK(!painted());
  // A start that fails leaves no page that would draw into memory which is not the screen's.
  page.write("T", {text_grid::color::white});
  chip.firmware.fb_out_of_memory = true;
  CHECK_EQ(end_of([&] { screen.start(); }).words, bcm2835::describe(fb_error::no_memory));
  const auto [again, after] = vtr::testing::panics_with([&] { (void)screen.page(); });
  CHECK(again);
}

TEST_CASE("pi screen: the order of the colors and the length of a line are the firmware's") {
  for (const std::uint32_t order : {0u, 1u}) {
    wall one;
    one.chip.firmware.fb_own_order = order;
    one.chip.firmware.fb_line_padding = 64;
    CHECK_EQ(one.start().words, "");
    const auto& view = one.screen.view();
    REQUIRE(view.valid());
    CHECK_EQ(view.stride, 640u + 16);
    CHECK(view.format == (order == 1 ? text_grid::rgbx_8888 : text_grid::bgrx_8888));
    // At most one picture is left with the firmware.
    CHECK_EQ(one.chip.firmware.fb_allocations - one.chip.firmware.fb_releases, 1u);
    std::array<text_grid::cell, pi::screen<640, 360>::cells> cells;
    text_grid::grid page(view, cells);
    page.status("", {text_grid::color::white, text_grid::color::red});
    page.paint();
    CHECK(one.byte(3, 5, order == 1 ? 0 : 2) > 100);
    CHECK(one.byte(3, 5, order == 1 ? 2 : 0) < 100);
  }
}

TEST_CASE("pi screen: each way in which there is no picture has its words, and leaves none") {
  struct row {
    void (*fault)(sim_chip&, bool on);
    const char* words;
    errc code;
    thrown kind;
  };
  const auto say = [](fb_error why) { return bcm2835::describe(why); };
  const row rows[] = {
      {[](sim_chip& chip, bool on) { chip.firmware.fb_max = on ? 320 : 4096; },
       say(fb_error::not_as_asked), errc::unsupported, thrown::invalid_argument},
      {[](sim_chip& chip, bool on) { chip.firmware.fb_out_of_memory = on; },
       say(fb_error::no_memory), errc::unsupported, thrown::invalid_argument},
      {[](sim_chip& chip, bool on) { chip.firmware.fb_short_pitch = on; },
       say(fb_error::bad_layout), errc::io_failure, thrown::io_failure},
      {[](sim_chip& chip, bool on) { chip.firmware.fb_line_padding = on ? 2 : 0; },
       say(fb_error::bad_layout), errc::io_failure, thrown::io_failure},
      {[](sim_chip& chip, bool on) { chip.firmware.fb_in_arm_memory = on; },
       say(fb_error::overlaps_arm_memory), errc::io_failure, thrown::io_failure},
      {[](sim_chip& chip, bool on) { chip.firmware.unknown_tags = on; },
       bcm2835::describe(bcm2835::property_error::tag_unanswered), errc::unsupported,
       thrown::invalid_argument},
      {[](sim_chip& chip, bool on) { chip.refuses_screen = on; },
       describe(pi::start_up_error::no_screen), errc::unsupported, thrown::invalid_argument},
  };
  for (const row& r : rows) {
    wall one;
    (void)one.computer.check();
    r.fault(one.chip, true);
    const ended how = one.start();
    CHECK_EQ(how.words, r.words);
    CHECK(how.code == r.code);
    CHECK(how.kind == r.kind);
    CHECK(!one.screen.view().valid());
    CHECK(!one.chip.firmware.fb_allocated);
    r.fault(one.chip, false);
    CHECK_EQ(one.start().words, "");
    CHECK(one.screen.view().valid());
  }
}

TEST_CASE("pi screen: a firmware that does not answer is said, and a later start works") {
  wall one;
  (void)one.computer.check();
  (void)one.computer.firmware().arm_memory();
  one.chip.mailbox.late = true;
  CHECK_EQ(one.start().words, bcm2835::describe(bcm2835::mailbox_error::no_answer));
  CHECK_EQ(one.start().words, bcm2835::describe(bcm2835::mailbox_error::abandoned));
  one.chip.mailbox.answer_held();
  one.chip.mailbox.late = false;
  CHECK_EQ(one.start().words, "");
  CHECK(one.screen.view().valid());
}

TEST_CASE("pi screen: it starts wherever it lies in memory, its question across two pages too") {
  using picture = pi::screen<640, 360>;
  constexpr std::size_t page = 4096;
  static_assert(sizeof(picture) < page && page % alignof(picture) == 0);
  sim::world world;
  sim_chip chip(world);
  sim_chip::computer_type computer(chip);
  alignas(page) static std::array<std::byte, 2 * page> room;
  for (std::size_t at = page - sizeof(picture); at <= page; at += alignof(picture)) {
    auto* screen = new (room.data() + at) picture(computer);
    CHECK_EQ(end_of([&] { screen->start(); }).words, "");
    CHECK(screen->view().valid());
    screen->~picture();
  }
}

TEST_CASE("pi screen: its start while others wait for the firmware leaves them their answers") {
  wall one;
  (void)one.computer.check();
  alignas(64) std::array<std::uint32_t, 64> words{};
  REQUIRE(one.computer.firmware().use(words).has_value());
  one.computer.run([](wall& on) -> task<void> {
    std::optional<bool> known;
    const auto ask = [](wall& of, std::optional<bool>& out) -> task<void> {
      const auto heat = co_await of.computer.temperature();
      out = heat.known();
    };
    start_detached(ask(on, known));
    CHECK_EQ(on.start().words, "");
    co_await on.computer.time().sleep_for(milliseconds(150));
    CHECK(known == true);
  }(one));
  // The next questions do not go through the memory of the screen.
  const auto before = one.computer.firmware().use(words);
  REQUIRE(before.has_value());
  CHECK(before->data() == words.data());
}
