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
      : in(std::move(script), {}, {}, releases, false) {}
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
    if (in.client.current() != dhcp::state::bound || in.address().is_any())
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
                                                    .bound = seconds(7), // as run() documents
                                                    .settle = seconds(25)});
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

TEST_CASE("dhcp: over a slow link only a lease whose ACK had not come is left at a stop") {
  // 40 ms each way, so the server's link address is found within release_linger. The client cannot
  // give back what it does not know that it was given (README, "Known hazards"); its next run
  // asks again and gets the same address.
  std::size_t unheard = 0;
  struct slow_world : swept_world {
    explicit slow_world(std::size_t* count) : swept_world(refusing_server{}), unheard(count) {
      in.network.seg.config().latency = milliseconds(40);
    }
    std::string left() const {
      const std::string what = swept_world::left();
      if (runs == 1 && in.client.stats().acks == 0 && what == "the server holds a lease") {
        ++*unheard;
        return "";
      }
      return what;
    }
    std::size_t* unheard;
  };
  const auto r = net::testing::sweep_stops([&] { return std::make_unique<slow_world>(&unheard); },
                                           sweep_plan{.length = seconds(8),
                                                      .step = milliseconds(10),
                                                      .bound = seconds(7),
                                                      .settle = seconds(25),
                                                      .arrival = milliseconds(100)});
  CHECK_EQ(r.failure, std::string());
  CHECK(unheard >= 1);
  CHECK(unheard <= 9); // the 80 ms from the REQUEST to its ACK
}

namespace {

// `event` at each moment of a client's first `length`, then whether it has a lease.
template <class Event>
sweep_result events(refusing_server script, duration length, Event event) {
  return net::testing::sweep_events(
      [&] { return std::make_unique<swept_world>(script); },
      sweep_plan{
          .length = length, .step = milliseconds(250), .bound = seconds(7), .settle = seconds(45)},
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
  world.run(milliseconds(500));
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
  CHECK(nth >= 1); // the states' block; without elision each send's and receive's too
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
