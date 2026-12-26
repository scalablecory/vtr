// The zoned display's chain (zoned_config::chain): the newest request (a start in a served
// lane whose parent is no request), its parents and what it starts marked, a sibling and an
// older request not; a newer request taking the mark; a request's fetch not taking it; the
// mark's pixels (a strip at the row's left edge in its lane's colour, and nothing else); a
// row that leaves the chain drawn again; none without the config's flag.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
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
    {.category = log::cat::tls.id, .name = "TLS", .ink = 0x6fd6a8, .zone = 0},
    {.category = log::cat::net.id, .name = "NET", .ink = 0xf5b26b, .zone = 1},
    // Served in another zone than HTTP's: a request there leaves the Web zone's rows as
    // they were, but for the chain.
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0xc9a0ff, .zone = 1, .served = true},
};
constexpr zone_spec zones[] = {{"Web", 9}, {"Network", 6}};
constexpr zoned_config chained{.lanes = lanes, .zones = zones, .chain = true};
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
  // Whether the shown row whose label is `label` is marked in the chain; false when no row
  // shows it (a CHECK says so).
  bool marked(std::string_view label) const {
    for (std::size_t z = 0; z < 2; ++z)
      for (std::size_t r = 0; r < sink.zone_rows(z); ++r) {
        const zoned_sink::row_view row = sink.shown(z, r);
        if (row.label == label)
          return row.chain;
      }
    const bool shown = false; // no row shows the label
    CHECK(shown);
    return false;
  }
};

} // namespace

TEST_CASE("zoned display: the newest request, its connection and what it starts are in its "
          "chain; a sibling on the connection is not") {
  screen s(chained);
  auto listener = s.lg.start<log::cat::net, "listen :80">();
  auto connection = s.lg.start<log::cat::net, "client 10.0.0.4">(listener.id());
  auto handshake = s.lg.start<log::cat::tls, "handshake">(connection.id());
  auto request = s.lg.start<log::cat::http, "GET /a">(connection.id());
  auto beside = s.lg.start<log::cat::net, "write log">(request.id());
  auto fetch = s.lg.start<log::cat::http, "GET upstream/">(request.id());
  auto lookup = s.lg.start<log::cat::net, "resolve upstream">(fetch.id());
  s.paint();
  CHECK(s.marked("GET /a"));
  CHECK(s.marked("client 10.0.0.4"));
  CHECK(s.marked("listen :80"));       // two parents up
  CHECK(s.marked("GET upstream/"));    // a fetch the request started: under it, not the root
  CHECK(s.marked("resolve upstream")); // two below
  CHECK(s.marked("write log"));        // beside the fetch: so the fetch is not the root
  CHECK(!s.marked("handshake"));
  beside.done<"done">();
  lookup.done<"10.0.0.9">();
  listener.done<"closed">();
  // An ended request keeps its chain until a newer one comes.
  fetch.done<"200">();
  request.done<"200">();
  s.paint();
  CHECK(s.marked("GET /a"));
  CHECK(s.marked("GET upstream/"));
  handshake.done<"done">();
  connection.done<"closed">();
}

TEST_CASE("zoned display: a newer request takes the chain from the older one and its "
          "connection") {
  screen s(chained);
  auto first = s.lg.start<log::cat::net, "client 10.0.0.4">();
  auto older = s.lg.start<log::cat::http, "GET /a">(first.id());
  auto second = s.lg.start<log::cat::net, "client 10.0.0.5">();
  s.paint();
  CHECK(s.marked("GET /a"));
  CHECK(!s.marked("client 10.0.0.5"));
  auto newer = s.lg.start<log::cat::http, "GET /b">(second.id());
  s.paint();
  CHECK(s.marked("GET /b"));
  CHECK(s.marked("client 10.0.0.5"));
  CHECK(!s.marked("GET /a"));
  CHECK(!s.marked("client 10.0.0.4"));
  // A request with no parent at all is a root too.
  auto alone = s.lg.start<log::cat::http, "GET /c">();
  s.paint();
  CHECK(s.marked("GET /c"));
  CHECK(!s.marked("GET /b"));
  alone.done<"200">();
  newer.done<"200">();
  older.done<"200">();
  second.done<"closed">();
  first.done<"closed">();
}

TEST_CASE("zoned display: the chain's mark is a strip of its lane's colour at each marked "
          "row's left edge, and nothing else differs") {
  screen with(chained), without(plain);
  for (screen* s : {&with, &without}) {
    auto connection = s->lg.start<log::cat::net, "client 10.0.0.4">();
    auto request = s->lg.start<log::cat::http, "GET /a">(connection.id());
    auto handshake = s->lg.start<log::cat::tls, "handshake">(connection.id());
    s->paint();
    // Let go without an end: the screens are compared as painted, all three live.
    (void)handshake.release();
    (void)request.release();
    (void)connection.release();
  }
  // Two rows marked (the request's and its connection's), each a strip chain_strip wide and
  // its row's height less 3 above and below; their pixels the HTTP and NET lanes' inks.
  const auto strip = layout::chain_strip * (layout::row_height - 6);
  int differ = 0, http = 0, net = 0;
  for (std::size_t at = 0; at < with.back.size(); ++at)
    if (with.back[at] != without.back[at]) {
      ++differ;
      http += with.back[at] == lanes[0].ink ? 1 : 0;
      net += with.back[at] == lanes[2].ink ? 1 : 0;
    }
  CHECK_EQ(differ, 2 * strip);
  CHECK_EQ(http, strip);
  CHECK_EQ(net, strip);
}

TEST_CASE("zoned display: a row that leaves the chain is drawn again without its strip") {
  // The older request's row: the same line, state and text before and after, and the newer
  // request in the other zone, so only the chain's mark can make the row drawn again.
  screen moved(chained), fresh(chained);
  auto older = moved.lg.start<log::cat::http, "GET /a">();
  older.done<"200">();
  moved.paint();
  CHECK(moved.marked("GET /a"));
  auto newer = moved.lg.start<log::cat::dns, "query b.test">();
  moved.paint();
  // The same rows drawn once, from the start, with the chain already on the query.
  auto first = fresh.lg.start<log::cat::http, "GET /a">();
  first.done<"200">();
  auto second = fresh.lg.start<log::cat::dns, "query b.test">();
  fresh.paint();
  CHECK(!moved.marked("GET /a"));
  // The zones, below the waterfall (its lanes, 24 each from 78: canvas_zoned_test's
  // lanes_top), whose bars differ by when each paint saw them.
  constexpr std::size_t zones_top = 78 + 24 * std::size(lanes);
  const bool same = std::equal(moved.back.begin() + zones_top * 1024, moved.back.end(),
                               fresh.back.begin() + zones_top * 1024);
  CHECK(same);
  newer.done<"200">();
  second.done<"200">();
}

TEST_CASE("zoned display: without the config's chain no row is marked") {
  screen s(plain);
  auto connection = s.lg.start<log::cat::net, "client 10.0.0.4">();
  auto request = s.lg.start<log::cat::http, "GET /a">(connection.id());
  s.paint();
  CHECK(!s.marked("GET /a"));
  CHECK(!s.marked("client 10.0.0.4"));
  request.done<"200">();
  connection.done<"closed">();
}
