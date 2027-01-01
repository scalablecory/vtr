// What streaming handlers write with io::more: it shares datagrams with what other handlers write
// in the next rounds of the ready tasks, and waits for no time, no client and for 16 rounds at most
// (server.hpp, "Rounds"). No time passes on the virtual clock between two rounds, so a case looks
// at the datagrams of one moment.
#include "http3_server_scenario.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/io/rounds.hpp>
#include <vtr/sim/search.hpp>

using namespace http3_server_scenario;

static_assert(io::gives_rounds<exec::executor>);

namespace {

// The server's socket, which notes the size of each datagram that it is given.
struct noting_socket : socket_t {
  explicit noting_socket(socket_t below) : socket_t(std::move(below)) {}
  auto send_to(lease datagram, endpoint_type to, io::cancel_token stop = {}) {
    sizes.push_back(datagram.size());
    return socket_t::send_to(std::move(datagram), to, stop);
  }
  std::vector<std::size_t> sizes;
};

// What one handler does once all run: `pieces` of `size` octets, each after `rounds` more rounds of
// the ready tasks or, with a `pause`, after that time.
struct part {
  std::size_t pieces = 1, size = 50;
  io::write_level level = io::more;
  unsigned rounds = 1;
  time::duration pause{};
  bool flushes = false; // behind the last
  bool late = false;    // its head goes with the first piece, with a field for QPACK's table
  // Seen by it: how many datagrams had gone after its last write, a round of the ready tasks later
  // for each entry.
  unsigned watches = 0;
  std::vector<std::size_t> seen{};
  bool flushed = false;
  std::size_t wrote = 0, others_wrote = 0; // pieces; the next part's when our flush ended
};

// A request "/3" is answered as parts[3] says. None ends before `over`.
struct choir {
  exec::executor* ex = nullptr;
  noting_socket* card = nullptr;
  std::vector<part> parts;
  std::size_t running = 0, done = 0;
  io::cancel_source start{}, over{};
  vtr::task<void> stream(const http::request_head& head, auto&, auto& out) {
    part& mine = parts.at(static_cast<std::size_t>(head.target[1] - '0'));
    if (mine.late)
      CHECK(out.add_field("x-late", std::string_view("a value that is new to the table")));
    else
      CHECK(co_await out.flush()); // the head
    ++running;
    co_await io::pause_until(*ex, ex->now() + time::seconds(60), start.token());
    const std::string piece(mine.size, static_cast<char>('a' + (&mine - parts.data())));
    for (std::size_t i = 0; i < mine.pieces; ++i) {
      CHECK(co_await out.write(std::string_view(piece), mine.level));
      ++mine.wrote;
      if (mine.pause != time::duration{})
        co_await io::pause_until(*ex, ex->now() + mine.pause, {});
      else if (i + 1 != mine.pieces)
        for (unsigned round = 0; round < mine.rounds; ++round)
          co_await ex->yield();
    }
    if (mine.flushes)
      mine.flushed = co_await out.flush();
    if (&mine != &parts.back())
      mine.others_wrote = (&mine + 1)->wrote;
    for (unsigned i = 0; i < mine.watches; ++i) {
      mine.seen.push_back(card->sizes.size());
      co_await ex->yield();
    }
    ++done;
    co_await io::pause_until(*ex, ex->now() + time::seconds(60), over.token());
  }
};

// All handlers of `parts` at their start, with nothing on its way. go() lets them run. `Client`:
// the client's windows.
template <class Client = storage>
struct stage {
  explicit stage(std::vector<part> parts, std::uint64_t seed = 1, double loss = 0,
                 turn_log* watch = nullptr)
      : singers{.parts = std::move(parts)},
        sc(singers, {.latency = time::milliseconds(5), .loss = loss}, seed, {}, watch) {
    singers.ex = &sc.fx.ex;
    singers.card = &sc.ss;
    for (std::size_t i = 0; i < singers.parts.size(); ++i)
      sc.app.requests.push_back(get("/" + std::to_string(i)));
    const auto late = static_cast<std::size_t>(std::ranges::count_if(singers.parts, &part::late));
    if (late != 0)
      sc.app.offers = {.qpack_max_table_capacity = 4096, .qpack_blocked_streams = 16};
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { // all have written their heads, and these have come
      const auto began =
          std::ranges::count_if(sc.app.requests, [](const auto& r) { return r.received != 0; });
      return singers.running == singers.parts.size() &&
             static_cast<std::size_t>(began) + late == singers.parts.size();
    }));
    (void)sc.fx.run_until([] { return false; }, time::milliseconds(200));
    sc.ss.sizes.clear();
    for (const auto& request : sc.app.requests)
      heads += request.received;
  }
  ~stage() {
    singers.start.request_cancel();
    singers.over.request_cancel();
  }
  // All that they do in this moment.
  void go() {
    singers.start.request_cancel();
    (void)sc.fx.run_until([] { return false; }, time::microseconds(10));
  }
  // Lets them end, and looks at what the client has.
  void ends() {
    singers.over.request_cancel();
    REQUIRE(sc.fx.run_until([&] { return sc.fetched; }, time::seconds(30)));
    for (std::size_t i = 0; i < singers.parts.size(); ++i) {
      const part& p = singers.parts[i];
      CHECK(sc.app.requests[i].response_body ==
            std::string(p.pieces * p.size, static_cast<char>('a' + i)));
    }
  }
  // Whether the client has all that they write: each piece in a DATA frame, behind the head.
  [[nodiscard]] bool all_came() const {
    std::size_t due = heads, came = 0;
    for (std::size_t i = 0; i < singers.parts.size(); ++i) {
      const part& p = singers.parts[i];
      due += p.pieces * (1 + quic::varint_size(p.size) + p.size);
      came += sc.app.requests[i].received;
    }
    return came == due;
  }
  [[nodiscard]] const std::vector<std::size_t>& sizes() const { return sc.ss.sizes; }
  choir singers;
  std::size_t heads = 0; // octets that the client had before go()
  scenario<choir, alloc::default_pool, 1, noting_socket, Client> sc;
};

constexpr std::size_t full = 1190; // octets, of 1200: no stream's frame fits behind them
} // namespace

TEST_CASE("http3 rounds: streams that write a little each round fill their datagrams") {
  stage s(std::vector<part>(8, part{.pieces = 15}));
  s.go();
  REQUIRE(s.singers.done == 8);
  // 8 times 15 pieces of 50 octets, each with 2 of a DATA frame's head: 6,240 octets.
  CHECK_EQ(s.sizes().size(), 6u);
  for (std::size_t i = 0; i + 1 < s.sizes().size(); ++i)
    CHECK(s.sizes()[i] >= full);
  s.ends();
}

TEST_CASE("http3 rounds: the pieces of several streams go as soon as they fill one datagram") {
  std::vector<part> parts(7, part{.pieces = 15}); // and one more: the client may have eight
  parts.push_back({.watches = 12});
  stage s(std::move(parts));
  s.go();
  const std::vector<std::size_t>& seen = s.singers.parts[7].seen;
  CHECK_EQ(seen.at(1), 0u); // 8 pieces of 52, then 7 a round: the third round fills it
  CHECK(seen.at(5) >= 1u);
  CHECK(s.sizes().at(0) >= full);
  s.ends();
}

TEST_CASE("http3 rounds: when no task is ready a piece goes at once") {
  stage s({part{.pieces = 10, .pause = time::microseconds(100)}});
  const std::uint64_t turns = s.sc.dstats.turns;
  s.go();
  CHECK_EQ(s.sizes().size(), 1u);
  CHECK_EQ(s.sc.dstats.turns - turns, 1u); // and not in a second turn of the connection
  (void)s.sc.fx.run_until([] { return false; }, time::milliseconds(2));
  CHECK_EQ(s.sizes().size(), 10u);
  s.ends();
}

TEST_CASE("http3 rounds: a round that brings nothing is the last, whoever is ready") {
  turn_log watch;
  for (turn_log* const with : {static_cast<turn_log*>(nullptr), &watch}) { // web::serve has one
    stage s({part{.watches = 40}}, 1, 0, with);
    s.go();
    const std::vector<std::size_t>& seen = s.singers.parts[0].seen;
    CHECK_EQ(s.sizes().size(), 1u);
    CHECK_EQ(seen.at(0), 0u);
    CHECK_EQ(seen.at(3), 1u);
    s.ends();
  }
  CHECK(watch.turns != 0);
}

TEST_CASE("http3 rounds: a handler that writes an octet each round holds another's bytes for 16 "
          "rounds and no longer") {
  stage s({part{.watches = 40}, part{.pieces = 200, .size = 1}});
  s.go();
  const std::vector<std::size_t>& seen = s.singers.parts[0].seen;
  CHECK_EQ(seen.at(14), 0u);
  CHECK_EQ(seen.at(19), 1u);
  s.ends();
}

TEST_CASE(
    "http3 rounds: a write or a flush sends what the others wrote with it, in the next turn") {
  for (const bool flushes : {false, true}) {
    for (const io::write_level level : {io::write, io::flush}) {
      if (flushes && level == io::write)
        continue;
      stage s({part{.level = flushes ? io::more : level, .flushes = flushes, .watches = 10},
               part{.pieces = 100, .size = 1}});
      s.go();
      const std::vector<std::size_t>& seen = s.singers.parts[0].seen;
      CHECK_EQ(seen.at(2), 1u);
      CHECK_EQ(s.singers.parts[0].flushed, flushes);
      CHECK(s.singers.parts[0].others_wrote <= 3); // no flush waits for the other's rounds
      s.ends();
    }
  }
}

TEST_CASE("http3 rounds: a head waits with the piece behind it, and so does what it puts into "
          "QPACK's table") {
  stage s({part{.late = true, .watches = 40}, part{.pieces = 40, .size = 1}});
  const quic::connection& ours = s.sc.srv->conn[0];
  constexpr quic::stream_id encoder_stream = 7; // the server's second one
  CHECK_EQ(ours.unacknowledged(encoder_stream), 0u);
  s.go();
  CHECK(ours.unacknowledged(encoder_stream) > 20u);
  const std::vector<std::size_t>& seen = s.singers.parts[0].seen;
  CHECK_EQ(seen.at(10), 0u);
  CHECK_EQ(seen.at(19), 1u); // (the test client can't read heads that refer to a table)
}

TEST_CASE("http3 rounds: full datagrams go before the round, and the tail after it") {
  stage s({part{.pieces = 2, .size = 3000, .watches = 20}});
  s.go();
  CHECK_EQ(s.sizes().size(), 6u); // 6,006 octets, and not 3 and 3 with two tails
  s.ends();
}

TEST_CASE("http3 rounds: a long response goes in full datagrams, also where QUIC's buffer ends") {
  // The server's buffer for a stream is 7 full datagrams and a tail; the client takes more.
  static_assert(stream_window == 8192);
  stage<quic::connection_storage<32, 8 * stream_window, 4096, 256>> s(
      {part{.pieces = 20, .size = 16'384}});
  s.go();
  REQUIRE(s.sc.fx.run_until([&] { return s.all_came(); }, time::seconds(5)));
  CHECK(s.sizes().size() > 280u);
  CHECK(std::ranges::count_if(s.sizes(), [](std::size_t size) { return size < full; }) <= 2);
  s.ends();
}

TEST_CASE("http3 rounds: what was written with io::more at the server's stop goes") {
  stage s({part{.watches = 3}, part{.pieces = 100, .size = 1}});
  s.sc.stop_server();
  (void)s.sc.fx.run_until([] { return false; }, time::milliseconds(100));
  s.sc.ss.sizes.clear();
  s.go();
  CHECK(s.singers.parts[0].seen.at(2) >= 1u);
  s.ends();
}

namespace {
// Handlers that write anything with any level, over a link that loses, and after any of their
// rounds: no piece waits once no task is ready. It forgives what a window holds back, and the tail
// of a response that QUIC has no room for yet, for as long as acknowledgments are due.
void any_level(sim::trial& t) {
  auto& dice = t.dice();
  constexpr std::array levels{io::more, io::more, io::write, io::flush};
  std::vector<part> parts;
  for (std::size_t i = 0; i < 1 + dice.below(7); ++i)
    parts.push_back({.pieces = 1 + dice.below(12),
                     .size = 1 + dice.below(dice.below(3) == 0 ? 3000 : 90),
                     .level = levels[dice.below(levels.size())],
                     .rounds = static_cast<unsigned>(1 + dice.below(4)),
                     .pause = time::microseconds(
                         static_cast<std::int64_t>(dice.below(3) == 0 ? dice.below(3000) : 0)),
                     .flushes = dice.below(4) == 0});
  const bool lossy = dice.below(2) == 0;
  const std::uint64_t seed = 1 + dice.below(1000);
  stage s(std::move(parts), seed, lossy ? 0.05 : 0);
  s.singers.start.request_cancel();
  REQUIRE(s.sc.fx.run_until([&] { return s.singers.done == s.singers.parts.size(); },
                            time::seconds(30)));
  (void)s.sc.fx.run_until([] { return false; }, time::microseconds(1));
  quic::connection& ours = s.sc.srv->conn[0];
  t.must(!ours.holds() || ours.release_held(false),
         "only the tail of a response that has more waits when no task is ready");
  // None of them has ended, so what waits for an end alone never comes.
  t.must(s.sc.fx.run_until([&] { return s.all_came(); },
                           lossy ? time::seconds(20) : time::milliseconds(300)),
         "what was written comes without another write");
  t.must(!ours.holds(), "and nothing waits");
  s.ends();
}
} // namespace

TEST_CASE("http3 rounds: with any levels every octet arrives, and none waits once the tasks rest") {
  CHECK(sim::search(40, any_level));
}
