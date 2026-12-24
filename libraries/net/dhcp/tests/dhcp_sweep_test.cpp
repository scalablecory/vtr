// dhcp_test: the client stopped at every quarter of a second of its life, against a server
// that is good, that goes away, that refuses, and whose address another host uses. After each
// stop neither the host nor the server holds what the client took, and it runs again.
#include "refusal_world.hpp"

#include <memory>
#include <string>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using namespace vtr::dhcp::testing;
using net::testing::sweep_plan;
using net::testing::sweep_result;

namespace {

// `script` says how the server behaves in the first run; before the second it is made good.
struct swept_world {
  explicit swept_world(refusing_server script, bool releases = true)
      : in(std::move(script), {}, {}, releases, false) {
    // Each way, so that the server's link address is found within release_linger.
    in.network.seg.config().latency = milliseconds(40);
  }
  net::testing::sim_network& network() { return in.network; }
  task<void> run(io::cancel_token until) {
    if (++runs == 2) {
      in.server.away = false;
      in.server.naks = 0;
    }
    co_await in.client.run(until);
  }
  std::string left() const {
    if (!in.address().is_any())
      return "the host has an address";
    if (in.release_on_stop && in.server.holds && in.network.w.now() < in.server.held_until)
      return "the server holds a lease";
    if (in.release_on_stop && in.slot)
      return "the store keeps a lease that was given back";
    // The first run may have been stopped before it used the address: only then is it kept.
    if (!in.release_on_stop && runs == 2 && !in.slot)
      return "the store has not the lease that the client used";
    return "";
  }
  std::string works() const {
    const dhcp::state now = in.client.current(); // renewing: the ACK may be on its way
    if ((now != dhcp::state::bound && now != dhcp::state::renewing) || in.address().is_any())
      return "it has no lease";
    return in.server.holds == in.address() ? "" : "the server did not give its address";
  }
  refusal_world in;
  unsigned runs = 0;
};

template <class Make>
sweep_result stops(Make make, duration length) {
  return net::testing::sweep_stops(make, sweep_plan{.length = length,
                                                    .step = milliseconds(250),
                                                    // The check, after an ACK that is under way.
                                                    .bound = milliseconds(7100),
                                                    .settle = seconds(25),
                                                    .arrival = milliseconds(100)});
}

} // namespace

TEST_CASE("dhcp: a stop at any moment gives the lease back, and the client runs again") {
  const auto r =
      stops([] { return std::make_unique<swept_world>(refusing_server{}); }, seconds(15));
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("dhcp: a client that is not to release ends at once at any moment, and runs again") {
  const auto r =
      stops([] { return std::make_unique<swept_world>(refusing_server{}, false); }, seconds(15));
  CHECK_EQ(r.failure, std::string());
  CHECK(r.slowest <= milliseconds(10)); // it has nothing to wait for
}

TEST_CASE("dhcp: a stop while the lease is renewed, rebound or over leaves nothing") {
  const auto r = stops(
      [] {
        auto world = std::make_unique<swept_world>(refusing_server{.lease_seconds = 40});
        world->network().w.at(instant{} + seconds(12),
                              [&w = *world] { w.in.server.away = w.runs == 1; });
        return world;
      },
      seconds(60)); // T1 at about 25 s, T2 at 40 s, the end at 45 s
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("dhcp: a stop between refusals leaves nothing, and the next run starts at once") {
  const auto r = stops(
      [] { return std::make_unique<swept_world>(refusing_server{.naks = always}); }, seconds(30));
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("dhcp: a stop while a used address is found and declined leaves nothing") {
  const auto r = stops(
      [] {
        auto world = std::make_unique<swept_world>(refusing_server{.after_decline = addr(60)});
        world->network().add_host(50);
        return world;
      },
      seconds(25));
  CHECK_EQ(r.failure, std::string());
}

namespace {
// Steps shorter than the link's latency, so that every message is on its way at some of the
// moments.
sweep_result slow_stops(refusing_server script, std::optional<dhcp::stored_lease> stored = {}) {
  return net::testing::sweep_stops(
      [&] {
        auto world = std::make_unique<swept_world>(script);
        world->in.slot = stored;
        return world;
      },
      sweep_plan{.length = seconds(8),
                 .step = milliseconds(10),
                 .bound = milliseconds(7100), // the check, and the ACK before it
                 .settle = seconds(25),
                 .arrival = milliseconds(100)});
}
} // namespace

TEST_CASE("dhcp: over a slow link a stop at any moment leaves nothing, between a REQUEST and its "
          "ACK or NAK too") {
  CHECK_EQ(slow_stops({}).failure, std::string());
  CHECK_EQ(slow_stops({.naks = always}).failure, std::string());
}

TEST_CASE("dhcp: a stopped client that is refused, or was, ends at once") {
  for (const auto when : {milliseconds(20), milliseconds(100)}) { // the NAK comes after 80 ms
    refusal_world world({.naks = 1});
    world.network.seg.config().latency = milliseconds(40);
    REQUIRE(world.reaches(dhcp::state::requesting, seconds(10)));
    world.run(when);
    CHECK(world.ends(milliseconds(70)));
    CHECK_EQ(world.client.stats().naks, 1u);
  }
}

TEST_CASE("dhcp: a stop while a bound address is confirmed releases it at once, and a stop of the "
          "next run finds no answer to wait for") {
  refusal_world world({}, {}, {}, true, false);
  world.client_ended = false;
  world.network.ex.spawn(world.run_client(world.stop.token()));
  REQUIRE(world.binds(seconds(20)));
  world.server.away = true;
  world.client.link_changed(true);
  world.run(milliseconds(20));
  CHECK(world.client.current() == dhcp::state::rebooting);
  CHECK(world.ends(milliseconds(110))); // release_linger
  CHECK(world.server.released == std::vector{addr(50)});
  world.client_ended = false;
  io::cancel_source again;
  world.network.ex.spawn(world.run_client(again.token()));
  world.run(milliseconds(20));
  again.request_cancel();
  world.run(milliseconds(20));
  CHECK(world.client_ended);
}

TEST_CASE("dhcp: over a slow link a stop at any moment leaves nothing of a stored lease that is "
          "asked for") {
  CHECK_EQ(slow_stops({}, dhcp::stored_lease{addr(50), addr(1)}).failure, std::string());
}

TEST_CASE("dhcp: a stop waits for the answer to a REQUEST for initial_retransmit from when it was "
          "sent, and sends no other") {
  refusing_server server{.away = true};
  for (const bool second : {false, true}) {
    refusal_world world(server, dhcp::stored_lease{addr(50), addr(1)});
    const std::size_t sent = second ? 2 : 1;
    REQUIRE(
        world.network.run_until([&] { return world.server.requests.size() == sent; }, seconds(10)));
    world.run(milliseconds(500));
    world.stop.request_cancel();
    world.run(milliseconds(3400));
    CHECK(!world.client_ended);
    CHECK(world.ends(milliseconds(200)));
    CHECK_EQ(world.server.requests.size(), sent);
  }
  refusal_world late(server, dhcp::stored_lease{addr(50), addr(1)});
  REQUIRE(late.network.run_until([&] { return late.server.requests.size() == 2; }, seconds(10)));
  late.run(milliseconds(4100)); // the second comes again after 7 to 9 s
  CHECK(late.ends(milliseconds(10)));
}

TEST_CASE("dhcp: a link that returns while a stopped client waits for an ACK, or just before, "
          "costs no release") {
  for (const bool before : {false, true}) {
    refusal_world world;
    world.network.seg.config().latency = milliseconds(40);
    REQUIRE(world.reaches(dhcp::state::requesting, seconds(10)));
    world.run(milliseconds(20)); // the REQUEST is on its way
    if (before)
      world.client.link_changed(true);
    world.run(milliseconds(5));
    world.stop.request_cancel();
    world.run(milliseconds(5));
    if (!before)
      world.client.link_changed(true);
    CHECK(world.ends(seconds(8)));
    world.run(milliseconds(100));
    CHECK(world.server.released == std::vector{addr(50)});
    CHECK(!world.server.holds.has_value());
  }
}

TEST_CASE("dhcp: a client whose REQUEST could not be sent ends at once at a stop") {
  refusal_world world({}, dhcp::stored_lease{addr(50), addr(1)}, {}, true, false);
  std::vector<lease> held;
  for (lease next = world.pool.try_acquire(); !next.empty(); next = world.pool.try_acquire()) {
    held.push_back(std::move(next));
    VTR_ASSERT(held.size() <= 8);
  }
  world.client_ended = false;
  world.network.ex.spawn(world.run_client(world.stop.token()));
  world.run(milliseconds(500));
  CHECK_EQ(world.client.stats().requests, 1u);
  CHECK(world.ends(milliseconds(10)));
}

namespace {

// `event` at each moment of a client's first `length`, then whether it has a lease.
template <class Event>
sweep_result events(refusing_server script, duration length, Event event) {
  return net::testing::sweep_events([&] { return std::make_unique<swept_world>(script); },
                                    sweep_plan{.length = length,
                                               .step = milliseconds(250),
                                               .bound = milliseconds(7100),
                                               .settle = seconds(45),
                                               .arrival = milliseconds(100)},
                                    event);
}

} // namespace

TEST_CASE("dhcp: a link that returns at any moment leaves the client with a lease") {
  std::uint64_t most = 0; // DISCOVERs of one world
  const auto r = events({.lease_seconds = 40}, seconds(50), [&](swept_world& world) {
    most = std::max<std::uint64_t>(most, world.in.client.stats().discovers);
    world.in.client.link_changed(false);
    world.in.client.link_changed(true);
  });
  CHECK_EQ(r.failure, std::string());
  CHECK_EQ(most, 1u);
}

TEST_CASE("dhcp: an address lost at any moment is replaced") {
  const auto r = events({}, seconds(15), [](swept_world& world) {
    world.in.server.offers = addr(60);
    world.in.client.address_lost();
  });
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("dhcp: a link that returns while a stopped client ends its check costs no release") {
  refusal_world world;
  REQUIRE(world.reaches(dhcp::state::probing, seconds(10)));
  world.run(milliseconds(1500));
  world.stop.request_cancel();
  world.run(milliseconds(2600)); // longer than the wait for an answer, from the REQUEST
  CHECK(!world.client_ended);
  world.client.link_changed(true); // the check starts again
  CHECK(world.ends(seconds(8)));
  CHECK(world.server.released == std::vector{addr(50)});
  CHECK(world.address().is_any());
}

TEST_CASE("dhcp: a client without a buffer for ten seconds from any moment has a lease after") {
  std::vector<lease> held;
  const auto r = events({.lease_seconds = 40}, seconds(50), [&](swept_world& world) {
    held.clear();
    for (lease next = world.in.pool.try_acquire(); !next.empty();
         next = world.in.pool.try_acquire()) {
      held.push_back(std::move(next));
      VTR_ASSERT(held.size() <= 8);
    }
    world.network().w.at(world.network().w.now() + seconds(10), [&held] { held.clear(); });
  });
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("dhcp: a frame refused, whichever it is, ends the run and leaves no address; the "
          "client runs again") {
  bool refused = true;
  std::size_t nth = 0;
  for (; refused; ++nth) {
    REQUIRE(nth < 100);
    refusal_world world({}, {}, {}, true, false);
    world.frames.refuse_after = nth;
    world.frames.refusals = 1;
    world.client_ended = false;
    world.network.ex.spawn(world.run_client(world.stop.token()));
    world.run(seconds(80)); // past a renewal
    refused = world.frames.refused != 0;
    CHECK_EQ(world.client_ended, refused);
    CHECK_EQ(world.client_threw, refused);
    if (!refused)
      break;
    CHECK(world.address().is_any());
    CHECK_EQ(world.frames.in_use(), 0u);
    world.client_ended = false;
    world.network.ex.spawn(world.run_client(world.stop.token()));
    CHECK(world.binds(seconds(20)));
  }
  CHECK(nth >= 2); // run's and the states' block; without elision each send's and receive's too
}

// --- a stranger ---------------------------------------------------------------------------

namespace {
// Ten replies a second to `to`, as a server that guesses: ACKs of .66 and NAKs, each with
// another transaction ID.
task<void> guess(exec::executor& ex, net::stack& st, io::mac_address victim, io::ipv4_address to,
                 io::cancel_token stop, bool* ended) {
  auto socket = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  refusing_server fake{.naks = 0, .id = addr(66), .acks = addr(66)};
  for (std::uint32_t xid = 1; !stop.requested(); ++xid) {
    fake.requests.assign(1, st.now());
    fake.naks = xid % 2;
    dhcp::message asked;
    asked.type = dhcp::message_type::request;
    asked.xid = xid;
    asked.chaddr = victim;
    lease out = pool.try_acquire();
    out.commit(fake.write_reply(out.spare(), asked));
    (void)co_await socket.send_to(std::move(out), {to, dhcp::client_port});
    co_await io::pause_until(ex, st.now() + milliseconds(100), stop);
  }
  *ended = true;
}
} // namespace

TEST_CASE("dhcp: replies with another transaction's ID neither give nor take an address, "
          "broadcast or sent to the client") {
  for (const auto to : {io::ipv4_address::broadcast(), addr(50)}) {
    refusal_world world;
    io::cancel_source stop_guessing;
    bool ended = false;
    world.network.ex.spawn(guess(world.network.ex, world.network.add_host(66).net,
                                 world.client_host.net.mac(), to, stop_guessing.token(), &ended));
    REQUIRE(world.binds(seconds(20)));
    world.run(seconds(200)); // renewals of its 120 s lease
    CHECK(world.address() == addr(50));
    CHECK_EQ(world.server.discovers.size(), 1u);
    CHECK_EQ(world.client.stats().naks, 0u);
    CHECK(world.client.stats().ignored > 0u);
    stop_guessing.request_cancel();
    world.run(milliseconds(10));
    CHECK(ended);
  }
}

// --- a long time --------------------------------------------------------------------------

TEST_CASE("dhcp: a year of one-hour leases, a link flap a week and a silent day a month, on "
          "one address") {
  refusal_world world({.lease_seconds = 3600});
  REQUIRE(world.binds(seconds(20)));
  constexpr duration day = seconds(24 * 3600);
  for (int days = 1; days <= 365; ++days) {
    world.server.away = days % 30 == 0;
    if (days % 7 == 0)
      world.client.link_changed(true);
    world.run(day);
  }
  world.server.away = false;
  world.run(seconds(200));
  CHECK(world.client.current() == dhcp::state::bound);
  CHECK(world.address() == addr(50));
  CHECK_EQ(world.client.stats().expirations, 12u);
  // A renewal each half hour on the days with a server, and on the others a DISCOVER about
  // each minute.
  CHECK(world.server.requests.size() >= 340u * 48);
  CHECK(world.server.requests.size() <= 366u * 52);
  CHECK(world.server.discovers.size() <= 12u * 24 * 62);
}
