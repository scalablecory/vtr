// http3::server when there is no memory for a coroutine: the server goes on, its connections and
// the handler that runs with it, and the client gets its answer. A refused frame of a handler
// is in http3_server_bounds_test.cpp.
#include "http3_server_scenario.hpp"

#include <vtr/allocators/testing/refuse_nth.hpp>

using namespace http3_server_scenario;
using refused_frames::refuse_nth;

namespace {

// A server whose handler waits a second for its one client, both quiet.
struct waiting_request {
  waiting_request() : handler{nullptr, time::seconds(1)}, sc(handler) {
    handler.ex = &sc.fx.ex;
    sc.app.requests.push_back(get("/slow"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
    (void)sc.fx.run_until([] { return false; }, time::milliseconds(200));
  }
  awaited_handler handler;
  scenario<awaited_handler> sc;
};

struct in_a_millisecond {
  std::size_t refused;
  std::uint64_t turns, sent;
};

// What the server does and asks for within a millisecond of its turn; what it sends is under way
// for five, so that no frame of the client's is refused.
in_a_millisecond refused_at(waiting_request& at, std::size_t which, std::size_t count) {
  const quic::driver_stats before = at.sc.dstats;
  refuse_nth refusal(which, count);
  poke(at.sc);
  (void)at.sc.fx.run_until([] { return false; }, time::milliseconds(1));
  return {.refused = refusal.refused(),
          .turns = at.sc.dstats.turns - before.turns,
          .sent = at.sc.dstats.datagrams_out - before.datagrams_out};
}

task<void> nothing() { co_return; }

} // namespace

TEST_CASE("http3 server: once it serves, its driver sends and waits without asking for memory") {
  waiting_request at;
  const in_a_millisecond did = refused_at(at, 1, refuse_nth::every_later);
  CHECK(did.turns >= 1u);
  CHECK(did.sent >= 1u);
  CHECK_EQ(did.refused, 0u);
  // The refusal is one: a coroutine that is called through a pointer finds no memory.
  task<void> (*volatile ask)() = &nothing;
  bool threw = false;
  {
    const refuse_nth refusal(1);
    try {
      auto refused = ask();
    } catch (const vtr::out_of_space&) {
      threw = true;
    }
  }
  CHECK(threw);
}

TEST_CASE("http3 server: a coroutine that finds no memory during a turn costs no connection") {
  for (const std::size_t count : {std::size_t{1}, refuse_nth::every_later}) {
    std::size_t n = 1;
    for (bool more = true; more; ++n) {
      REQUIRE(n < 50u);
      waiting_request at;
      more = refused_at(at, n, count).refused != 0;
      CHECK(!at.sc.served);
      CHECK_EQ(at.sc.server.running(), 1u);
      REQUIRE(at.sc.fx.run_until([&] { return at.sc.fetched || at.sc.served; }));
      CHECK(!at.sc.served);
      CHECK_EQ(at.sc.app.requests[0].status, 200u);
      CHECK_EQ(at.sc.app.requests[0].response_body, "/slow");
    }
  }
}
