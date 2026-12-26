// The zoned display's visitor (zoned_config::visitor_key): the tag after `you=` in the newest
// request for the stream (`/log?`) marks the rows whose label holds that tag, whole, and no other:
// not another page's behind the same address, not a tag the visitor's starts with; a newer stream
// taking it, a stream with no tag or one too long not; a start outside a served lane not; the
// word's pixels at the label column's end; a row that stops being the visitor's drawn again; a
// label drawn without the key's query parameters, whoever's; nothing without the key.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>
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
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.category = log::cat::net.id, .name = "NET", .ink = 0xf5b26b, .zone = 1},
    // Served in another zone than HTTP's: a stream there leaves the Web zone's rows where
    // they were.
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0xc9a0ff, .zone = 1, .served = true},
};
constexpr zone_spec zones[] = {{"Web", 9}, {"Network", 6}};
constexpr zoned_config visiting{
    .lanes = lanes, .zones = zones, .visitor_key = "you=", .visitor_stream = "/log?"};
constexpr zoned_config plain{.lanes = lanes, .zones = zones};

using zoned_logger = log::logger<log::config, log::sinks<zoned_sink&>>;

// A 1024 by 768 screen (BGR, as QEMU's), the sink over `config` and a logger writing to it.
struct screen {
  explicit screen(const zoned_config& config)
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
  // Whether the shown row whose label is `label` is the visitor's; false when no row shows
  // it (a CHECK says so).
  bool yours(std::string_view label) const {
    for (std::size_t z = 0; z < 2; ++z)
      for (std::size_t r = 0; r < sink.zone_rows(z); ++r) {
        const zoned_sink::row_view row = sink.shown(z, r);
        if (row.label == label)
          return row.you;
      }
    const bool shown = false; // no row shows the label
    CHECK(shown);
    return false;
  }
};

} // namespace

TEST_CASE("zoned display: the newest stream's tag marks its page's requests and no other "
          "page's, behind the same address or with a longer tag") {
  screen s(visiting);
  auto stream = s.lg.start<log::cat::http, "10.0.0.4 GET /log?you=k3x9 HTTP/1.1">();
  auto own = s.lg.start<log::cat::http, "10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1">();
  auto joined = s.lg.start<log::cat::http, "10.0.0.4 GET /a?b=1&you=k3x9&c=2 HTTP/1.1">();
  auto other = s.lg.start<log::cat::http, "10.0.0.4 GET /ntp?you=q7 HTTP/1.1">();
  auto longer = s.lg.start<log::cat::http, "10.0.0.4 GET /now?you=k3x9z HTTP/1.1">();
  auto bare = s.lg.start<log::cat::http, "10.0.0.4 GET /now HTTP/1.1">();
  auto cut = s.lg.start<log::cat::http, "10.0.0.4 GET /now?you=k3x9">();
  s.paint();
  CHECK(s.yours("10.0.0.4 GET /log?you=k3x9 HTTP/1.1"));
  CHECK(s.yours("10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1"));
  CHECK(s.yours("10.0.0.4 GET /a?b=1&you=k3x9&c=2 HTTP/1.1"));
  CHECK(s.yours("10.0.0.4 GET /now?you=k3x9")); // at the label's end
  CHECK(!s.yours("10.0.0.4 GET /ntp?you=q7 HTTP/1.1"));
  CHECK(!s.yours("10.0.0.4 GET /now?you=k3x9z HTTP/1.1"));
  CHECK(!s.yours("10.0.0.4 GET /now HTTP/1.1"));
  for (auto* op : {&stream, &own, &joined, &other, &longer, &bare, &cut})
    op->done<"200">();
}

TEST_CASE("zoned display: a newer stream takes the visitor; one without a tag, with one "
          "too long or outside a served lane leaves it") {
  screen s(visiting);
  // Before any stream there is no visitor: an empty tag marks nobody.
  auto empty = s.lg.start<log::cat::http, "10.0.0.4 GET /ntp?you= HTTP/1.1">();
  s.paint();
  CHECK(!s.yours("10.0.0.4 GET /ntp?you= HTTP/1.1"));
  empty.done<"200">();
  auto first = s.lg.start<log::cat::http, "10.0.0.4 GET /log?you=k3x9 HTTP/1.1">();
  auto mine = s.lg.start<log::cat::http, "10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1">();
  auto theirs = s.lg.start<log::cat::http, "10.0.0.4 GET /ntp?you=q7 HTTP/1.1">();
  s.paint();
  CHECK(s.yours("10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1"));
  // No tag, a tag of visitor_tag_bytes + 1, and the stream's text in a lane not served.
  auto untagged = s.lg.start<log::cat::http, "10.0.0.5 GET /log? HTTP/1.1">();
  auto huge = s.lg.start<log::cat::http, "10.0.0.5 GET /log?you=0123456789abcdefg HTTP/1.1">();
  auto elsewhere = s.lg.start<log::cat::net, "fetch /log?you=q7">();
  s.paint();
  CHECK(s.yours("10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1"));
  CHECK(!s.yours("10.0.0.4 GET /ntp?you=q7 HTTP/1.1"));
  auto second = s.lg.start<log::cat::http, "10.0.0.4 GET /log?you=q7 HTTP/1.1">();
  s.paint();
  CHECK(s.yours("10.0.0.4 GET /ntp?you=q7 HTTP/1.1"));
  CHECK(!s.yours("10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1"));
  // A tag of visitor_tag_bytes exactly is kept.
  auto full = s.lg.start<log::cat::http, "10.0.0.6 GET /log?you=0123456789abcdef HTTP/1.1">();
  s.paint();
  CHECK(s.yours("10.0.0.6 GET /log?you=0123456789abcdef HTTP/1.1"));
  CHECK(!s.yours("10.0.0.4 GET /ntp?you=q7 HTTP/1.1"));
  for (auto* op : {&first, &mine, &theirs, &untagged, &huge, &second, &full})
    op->done<"200">();
  elsewhere.done<"done">();
}

TEST_CASE("zoned display: a visitor's row says \"you\" in its lane's colour at its label "
          "column's end and is drawn again when it is no longer theirs") {
  // The plain screen's stream untagged: the visiting one draws its label without the tag.
  screen with(visiting), without(plain);
  auto stream = with.lg.start<log::cat::http, "10.0.0.4 GET /log?you=k3x9 HTTP/1.1">();
  auto plain_stream = without.lg.start<log::cat::http, "10.0.0.4 GET /log HTTP/1.1">();
  for (screen* s : {&with, &without})
    s->paint();
  stream.done<"200">();
  plain_stream.done<"200">();
  for (screen* s : {&with, &without})
    s->paint();
  // Only the stream's row differs: the word in the HTTP lane's ink, nothing in another.
  std::size_t top = 768, bottom = 0, left = 1024, ink = 0;
  for (std::size_t at = 0; at < with.back.size(); ++at)
    if (with.back[at] != without.back[at]) {
      top = std::min(top, at / 1024), bottom = std::max(bottom, at / 1024);
      left = std::min(left, at % 1024);
      ink += with.back[at] == lanes[0].ink ? 1 : 0;
    }
  CHECK(ink > 0);
  REQUIRE(bottom >= top);
  CHECK(bottom - top < static_cast<std::size_t>(layout::row_height)); // one row
  CHECK(left > 512); // at the label column's end, not its start
  // A newer stream with another tag, in the other zone: the old row, where it was, is drawn
  // as one never the visitor's.
  auto newer = with.lg.start<log::cat::dns, "10.0.0.5 GET /log?you=q7 HTTP/1.1">();
  with.paint();
  auto same = without.lg.start<log::cat::dns, "10.0.0.5 GET /log?you=q7 HTTP/1.1">();
  without.paint();
  CHECK(!with.yours("10.0.0.4 GET /log?you=k3x9 HTTP/1.1"));
  CHECK(std::equal(with.back.begin() + static_cast<std::ptrdiff_t>(top * 1024),
                   with.back.begin() + static_cast<std::ptrdiff_t>((bottom + 1) * 1024),
                   without.back.begin() + static_cast<std::ptrdiff_t>(top * 1024)));
  newer.done<"200">();
  same.done<"200">();
}

TEST_CASE("zoned display: a row's label is drawn without the visitor key's query "
          "parameters, anybody's, and with the key elsewhere as it is") {
  // Each tagged label drawn as the plain screen draws the untagged one, to the pixel.
  screen with(visiting), without(plain);
  auto a = with.lg.start<log::cat::http, "10.0.0.4 GET /ntp?you=q7 HTTP/1.1">();
  auto b = with.lg.start<log::cat::http, "10.0.0.4 GET /a?b=1&you=q7&c=2 HTTP/1.1">();
  auto c = with.lg.start<log::cat::http, "10.0.0.4 GET /a?you=q7&c=2 HTTP/1.1">();
  auto d = with.lg.start<log::cat::http, "10.0.0.4 GET /a?b=1&you=q7">();
  auto e = with.lg.start<log::cat::net, "you=q7 at the start, /x/you=q7 in a path">();
  auto f = with.lg.start<log::cat::http, "10.0.0.4 GET /two?you=q7&you=k3 HTTP/1.1">();
  auto a2 = without.lg.start<log::cat::http, "10.0.0.4 GET /ntp HTTP/1.1">();
  auto b2 = without.lg.start<log::cat::http, "10.0.0.4 GET /a?b=1&c=2 HTTP/1.1">();
  auto c2 = without.lg.start<log::cat::http, "10.0.0.4 GET /a?c=2 HTTP/1.1">();
  auto d2 = without.lg.start<log::cat::http, "10.0.0.4 GET /a?b=1">();
  auto e2 = without.lg.start<log::cat::net, "you=q7 at the start, /x/you=q7 in a path">();
  auto f2 = without.lg.start<log::cat::http, "10.0.0.4 GET /two HTTP/1.1">();
  with.paint();
  without.paint();
  CHECK(with.back == without.back);
  // The row keeps the label it was given.
  CHECK(!with.yours("10.0.0.4 GET /ntp?you=q7 HTTP/1.1"));
  for (auto* op : {&a, &b, &c, &d, &f, &a2, &b2, &c2, &d2, &f2})
    op->done<"200">();
  e.done<"done">();
  e2.done<"done">();
}

TEST_CASE("zoned display: without the config's visitor_key no row is marked") {
  screen s(plain);
  auto stream = s.lg.start<log::cat::http, "10.0.0.4 GET /log?you=k3x9 HTTP/1.1">();
  auto own = s.lg.start<log::cat::http, "10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1">();
  s.paint();
  CHECK(!s.yours("10.0.0.4 GET /log?you=k3x9 HTTP/1.1"));
  CHECK(!s.yours("10.0.0.4 GET /ntp?you=k3x9 HTTP/1.1"));
  stream.done<"200">();
  own.done<"200">();
}
