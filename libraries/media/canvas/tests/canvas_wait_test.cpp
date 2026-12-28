// The zoned display's waits (decision 0244 amendment A4): a wait record shows what a live
// operation waits on after its state, its deadline counted down from the record's instant
// plus the time left it carries, the wait alone when both do not fit the state's column, no
// time once the deadline is past, and nothing once it is over, its operation moves on or
// ends, or for a line already ended.
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>
#include <vtr/canvas/detail/zoned_waits.hpp>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::canvas;

namespace {

struct manual_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

constexpr lane_spec lanes[] = {
    {.category = log::cat::mdns.id, .name = "MDNS", .ink = 0x7aaeff, .zone = 0},
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0xc9a0ff, .zone = 0},
};
constexpr zone_spec zones[] = {{"Network", 8}};
constexpr zoned_config config{.lanes = lanes, .zones = zones};

using zoned_logger = log::logger<log::config, log::sinks<zoned_sink&>>;

struct screen {
  screen()
      : sink{surface(back, 1024, 768, 1024),
             {front.data(), 1024, 768, 1024, text_grid::bgrx_8888},
             config} {}
  manual_clock clock;
  std::vector<std::uint32_t> back = std::vector<std::uint32_t>(1024 * 768);
  std::vector<std::byte> front = std::vector<std::byte>(1024 * 768 * 4);
  zoned_sink sink;
  zoned_logger lg{time::clock_ref(clock), log::sinks<zoned_sink&>(sink)};

  void paint() {
    lg.drain_some(256);
    sink.paint(clock.at);
  }
  // The shown row whose label is `label` (a CHECK fails when none shows it).
  zoned_sink::row_view row(std::string_view label) const {
    for (std::size_t r = 0; r < sink.zone_rows(0); ++r)
      if (const zoned_sink::row_view seen = sink.shown(0, r); seen.label == label)
        return seen;
    const bool shown = false; // no row shows the label
    CHECK(shown);
    return {};
  }
};

std::string_view words(char (&out)[128], std::string_view state, std::string_view wait,
                       bool deadline, time::duration left, std::size_t cells = 40) {
  return canvas::detail::waiting_words(state, wait, deadline, left, cells, out);
}

} // namespace

TEST_CASE("zoned display: a waiting row's state column is its state, the wait and the time "
          "left, or the wait alone when both do not fit") {
  char out[128];
  CHECK_EQ(words(out, "probe 2 of 3", "timer", true, time::milliseconds(180)),
           "probe 2 of 3 · timer, 180 ms left");
  CHECK_EQ(words(out, "", "answer from 10.0.0.1", true, time::milliseconds(1800)),
           "answer from 10.0.0.1, 1.8 s left");
  CHECK_EQ(words(out, "", "window 0, 12288 queued", false, time::milliseconds(5)),
           "window 0, 12288 queued");
  // The wide column's 28 glyphs: 12 + 3 + 18, and one for the live ellipsis, do not fit.
  CHECK_EQ(words(out, "probe 2 of 3", "timer", true, time::milliseconds(180), 28),
           "timer, 180 ms left");
  // At the column's edge: 8 + 3 + 18 and the ellipsis fit 30, not 29 (the dot is one glyph).
  CHECK_EQ(words(out, "abcdefgh", "timer, 180 ms left", false, {}, 30),
           "abcdefgh · timer, 180 ms left");
  CHECK_EQ(words(out, "abcdefgh", "timer, 180 ms left", false, {}, 29), "timer, 180 ms left");
  // A state's middle dot is one glyph of two bytes: 12 + 3 + 18 + 1 fit 34, not 33.
  CHECK_EQ(words(out, "HTTP/1.1 · 3", "timer, 180 ms left", false, {}, 34),
           "HTTP/1.1 · 3 · timer, 180 ms left");
  CHECK_EQ(words(out, "HTTP/1.1 · 3", "timer, 180 ms left", false, {}, 33), "timer, 180 ms left");
}

TEST_CASE("zoned display: a deadline less than a millisecond away, or past, shows the wait "
          "without a time") {
  char out[128];
  CHECK_EQ(words(out, "probe 3 of 3", "timer", true, time::milliseconds(1)),
           "probe 3 of 3 · timer, 1.0 ms left");
  CHECK_EQ(words(out, "probe 3 of 3", "timer", true, time::microseconds(999)),
           "probe 3 of 3 · timer");
  CHECK_EQ(words(out, "probe 3 of 3", "timer", true, {}), "probe 3 of 3 · timer");
  CHECK_EQ(words(out, "probe 3 of 3", "timer", true, time::milliseconds(-40)),
           "probe 3 of 3 · timer");
}

TEST_CASE("zoned display: a wait record gives its row the wait and its deadline, the "
          "record's instant plus the time left") {
  screen s;
  s.clock.at = time::instant{1'000'000'000};
  auto claim = s.lg.start<log::cat::mdns, "claim {name}.local">("vtr");
  claim.progress<"probe {round} of {rounds}">(1u, 3u);
  s.clock.at = time::instant{1'010'000'000};
  claim.wait<"timer">(time::instant{1'260'000'000});
  s.paint();
  zoned_sink::row_view row = s.row("claim vtr.local");
  CHECK_EQ(row.text, "probe 1 of 3");
  CHECK_EQ(row.wait, "timer");
  CHECK(row.deadline);
  CHECK_EQ(row.until.ns, 1'260'000'000);
  // An amount: no deadline.
  auto lookup = s.lg.start<log::cat::dns, "A {name}">("pool.ntp.org");
  lookup.wait<"{n} queued">(3u);
  s.paint();
  row = s.row("A pool.ntp.org");
  CHECK_EQ(row.wait, "3 queued");
  CHECK(!row.deadline);
}

TEST_CASE("zoned display: a wait goes at its end, at the operation's next progress and at "
          "its end") {
  screen s;
  s.clock.at = time::instant{1'000'000'000};
  auto claim = s.lg.start<log::cat::mdns, "claim {name}.local">("vtr");
  claim.wait<"timer">(time::instant{1'250'000'000});
  s.paint();
  CHECK_EQ(s.row("claim vtr.local").wait, "timer");
  claim.waited();
  s.paint();
  CHECK_EQ(s.row("claim vtr.local").wait, "");
  CHECK(!s.row("claim vtr.local").deadline);

  claim.wait<"timer">(time::instant{1'500'000'000});
  claim.progress<"probe {round} of {rounds}">(2u, 3u);
  s.paint();
  CHECK_EQ(s.row("claim vtr.local").wait, "");
  CHECK_EQ(s.row("claim vtr.local").text, "probe 2 of 3");

  claim.wait<"timer">(time::instant{1'750'000'000});
  claim.done<"vtr.local serving">();
  s.paint();
  CHECK_EQ(s.row("claim vtr.local").wait, "");
}

TEST_CASE("zoned display: a wait record of a line already ended shows nothing") {
  screen s;
  s.clock.at = time::instant{1'000'000'000};
  // Its parts resumed after the end, as a seam that holds them could.
  auto lookup = s.lg.start<log::cat::dns, "A {name}">("pool.ntp.org");
  const log::op_parts parts = lookup.release();
  auto ending = s.lg.resume<log::level::info, log::cat::dns>(parts);
  ending.done<"found">();
  auto late = s.lg.resume<log::level::info, log::cat::dns>(parts);
  late.wait<"late">(time::instant{1'750'000'000});
  (void)late.release();
  s.paint();
  CHECK_EQ(s.row("A pool.ntp.org").wait, "");
  CHECK_EQ(s.row("A pool.ntp.org").text, "found");
}

TEST_CASE("zoned display: a drop warning takes a wait away with the state it marks unknown") {
  screen s;
  s.clock.at = time::instant{1'000'000'000};
  auto claim = s.lg.start<log::cat::mdns, "claim {name}.local">("vtr");
  claim.wait<"timer">(time::instant{1'250'000'000});
  s.lg.refuse(1); // a record lost after the wait: the drain warns of it, and nothing follows
  s.paint();
  const zoned_sink::row_view row = s.row("claim vtr.local");
  CHECK(row.state == line_state::unknown);
  CHECK_EQ(row.wait, "");
}

TEST_CASE("zoned display: a waiting row draws its wait and its time left, at the paints it "
          "already has") {
  // Three screens, the same records but for the wait: none, 250 ms left, 150 ms left.
  screen plain, near, far;
  for (screen* s : {&plain, &near, &far}) {
    s->clock.at = time::instant{1'000'000'000};
    auto claim = s->lg.start<log::cat::mdns, "claim {name}.local">("vtr");
    if (s == &far)
      claim.wait<"timer">(time::instant{1'250'000'000});
    if (s == &near)
      claim.wait<"timer">(time::instant{1'150'000'000});
    (void)claim.release();
    s->paint();
  }
  CHECK_EQ(plain.sink.stats().waits_drawn, 0u);
  CHECK_EQ(far.sink.stats().waits_drawn, 1u);
  CHECK(plain.front != far.front); // the wait's words
  CHECK(near.front != far.front);  // its time left
  const std::uint64_t first = far.sink.stats().rows_drawn;
  far.paint(); // the same instant: nothing changed, nothing drawn
  CHECK_EQ(far.sink.stats().rows_drawn, first);
}
