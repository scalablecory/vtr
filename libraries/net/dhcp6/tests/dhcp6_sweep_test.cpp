// dhcp6_test: the client stopped, or disturbed, at every quarter of a second of its life,
// against a server that remembers which lease it still holds. After a stop neither the host
// nor the server has the address, and the client runs again. And how it gives an address back:
// the Release and the Decline, sent until their Reply.
#include <vtr/net/testing/sim_network.hpp>

#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::sweep_plan;
using net::testing::sweep_result;

namespace {

using network6 = net::testing::basic_sim_network<net::testing::with_ipv6>;
using mt = dhcp6::message_type;

io::ipv6_address host_number(std::uint16_t host) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0, host);
}

// A server with one lease to give. It answers Solicit, Request, Renew, Rebind, Confirm,
// Release and Decline, and after a Decline it gives the next address.
struct one_lease_server {
  // A Release or a Decline as it came.
  struct returned {
    mt type;
    std::uint32_t head; // the type and the transaction's ID
    std::uint16_t elapsed;
    io::ipv6_address address, source;
    instant at;
  };
  bool away = false;    // it hears and does not answer
  bool insists = false; // it gives a declined address again
  bool forgets = false; // it answers the first Renew with NoBinding
  bool moves = false;   // and then gives the next address
  unsigned deaf = 0;    // it does not hear the first of the Releases and Declines
  dhcp6::status verdict = dhcp6::status::success; // on a Release or a Decline
  std::uint32_t preferred = 60, valid = 120;
  std::uint16_t next_host = 0x50;
  std::optional<io::ipv6_address> holds = {}; // given and not given back
  instant held_until = {};
  std::size_t solicits = 0, requests = 0, renews = 0, declines = 0;
  std::vector<returned> returns = {}; // those that it did not hear too

  // The reply to `in`, or nothing.
  std::vector<std::byte> answer(std::span<const std::byte> in, const dhcp6::duid& me, instant now,
                                const io::ipv6_address& source) {
    std::span<const std::byte> client;
    std::uint32_t iaid = 0;
    std::uint16_t elapsed = 0;
    io::ipv6_address named{}; // the IA's address, if it has one
    if (in.size() < 4 || !dhcp6::detail::for_each_option(
                             in.subspan(4), [&](std::uint16_t code, std::span<const std::byte> v) {
                               if (code == dhcp6::option::client_id)
                                 client = v;
                               else if (code == dhcp6::option::ia_na && v.size() >= 12)
                                 iaid = load_be32(v.data());
                               else if (code == dhcp6::option::elapsed_time && v.size() == 2)
                                 elapsed = load_be16(v.data());
                               if (code == dhcp6::option::ia_na && v.size() >= 32)
                                 std::memcpy(named.bytes.data(), v.data() + 16, 16);
                             }))
      return {};
    const mt asked{std::to_integer<std::uint8_t>(in[0])};
    if (asked == mt::release || asked == mt::decline) {
      returns.push_back({asked, load_be32(in.data()), elapsed, named, source, now});
      if (returns.size() <= deaf)
        return {};
    }
    solicits += asked == mt::solicit;
    requests += asked == mt::request;
    renews += asked == mt::renew;
    if (asked == mt::decline) {
      ++declines;
      if (!insists)
        ++next_host;
    }
    if ((asked == mt::release || asked == mt::decline) && holds == named)
      holds.reset();
    if (away)
      return {};
    const bool forgotten = forgets && asked == mt::renew;
    if (forgotten) {
      forgets = false;
      holds.reset();
      next_host = static_cast<std::uint16_t>(next_host + (moves ? 1 : 0));
    }
    std::vector<std::byte> out(in.begin(), in.begin() + 4); // the transaction's ID
    out[0] = static_cast<std::byte>(asked == mt::solicit ? mt::advertise : mt::reply);
    const auto option = [&out](std::uint16_t code, std::span<const std::byte> v) {
      const std::size_t at = out.size();
      out.resize(at + 4 + v.size());
      store_be16(out.data() + at, code);
      store_be16(out.data() + at + 2, static_cast<std::uint16_t>(v.size()));
      std::memcpy(out.data() + at + 4, v.data(), v.size());
    };
    option(dhcp6::option::client_id, client);
    option(dhcp6::option::server_id, me.view());
    if (forgotten) {
      std::byte ia[12 + 6]{};
      store_be32(ia, iaid);
      store_be16(ia + 12, dhcp6::option::status_code);
      store_be16(ia + 14, 2);
      store_be16(ia + 16, static_cast<std::uint16_t>(dhcp6::status::no_binding));
      option(dhcp6::option::ia_na, ia);
    } else if (asked == mt::solicit || asked == mt::request || asked == mt::renew ||
               asked == mt::rebind) {
      const io::ipv6_address given = host_number(next_host);
      std::byte ia[12 + 28]{}; // T1 and T2 of 0: the client's choice
      store_be32(ia, iaid);
      store_be16(ia + 12, dhcp6::option::ia_addr);
      store_be16(ia + 14, 24);
      std::memcpy(ia + 16, given.bytes.data(), 16);
      store_be32(ia + 32, preferred);
      store_be32(ia + 36, valid);
      option(dhcp6::option::ia_na, ia);
      if (asked != mt::solicit) {
        holds = given;
        held_until = now + seconds(valid);
      }
    } else {
      std::byte status[2];
      store_be16(status, static_cast<std::uint16_t>(verdict));
      option(dhcp6::option::status_code, status);
    }
    return out;
  }
};

task<void> serve(net::stack& st, one_lease_server& server, io::cancel_token stop) {
  // Its first replies fail, as values: its own link-local address is being checked yet.
  auto socket = *net::legacy::udp6_bind(st, dhcp6::server_port);
  VTR_ASSERT(st.join_group6(dhcp6::all_servers));
  const auto me = dhcp6::duid::from_mac(st.mac());
  fixed_buffer_pool<2048, 8> pool;
  while (!stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), stop);
    if (!got.status)
      co_return;
    const auto reply =
        server.answer(got.buffer.bytes(), me, st.now(), got.status->source.address());
    if (reply.empty())
      continue;
    lease out = pool.try_acquire();
    std::memcpy(out.append(static_cast<std::uint32_t>(reply.size())).data(), reply.data(),
                reply.size());
    (void)co_await socket.send_to(std::move(out), got.status->source);
  }
}

// The stack's adapter on a link whose router always says "managed" (RFC 4861 4.2).
struct managed_adapter : net::dhcp6_host_adapter {
  using dhcp6_host_adapter::dhcp6_host_adapter;
  [[nodiscard]] bool managed() noexcept { return true; }
  [[nodiscard]] bool other() noexcept { return false; }
};

using client6 = dhcp6::client<net::legacy::udp6_socket, exec::executor, managed_adapter,
                              vtr::testing::counting_frames>;

struct swept6_world {
  explicit swept6_world(one_lease_server script = {}, duration release_limit = seconds(20))
      : server(std::move(script)),
        config{.seed = {0x6468, 0x6336}, .release_limit = release_limit} {
    net.seg.config().latency = milliseconds(40);
    net.ex.spawn(serve(server_host.net, server, server_stop.token()));
  }
  swept6_world(const swept6_world&) = delete;
  swept6_world& operator=(const swept6_world&) = delete;
  ~swept6_world() {
    server_stop.request_cancel();
    (void)net.run_until([this] { return net.ex.stats().live_tasks == 0; }, seconds(1));
  }
  network6& network() { return net; }
  task<void> run(io::cancel_token stop) {
    if (++runs == 2)
      server.away = false;
    co_await client.run(stop);
  }
  void wait(duration span) { net::testing::detail::run_for(net, span); }
  bool has(const io::ipv6_address& a) const {
    const auto* slot = client_host.net.find_ipv6_address(a);
    return slot != nullptr && slot->state != net::v6::address_state::unused;
  }
  std::string left() const {
    for (std::uint16_t number = 0x50; number <= server.next_host; ++number)
      if (has(host_number(number)))
        return "the host has the address";
    return server.holds && net.w.now() < server.held_until ? "the server holds a lease" : "";
  }
  std::string works() const {
    const dhcp6::state now = client.current(); // renewing: the Reply may be on its way
    if ((now != dhcp6::state::bound && now != dhcp6::state::renewing) || !server.holds)
      return "it has no lease";
    const auto* slot = client_host.net.find_ipv6_address(*server.holds);
    return slot != nullptr && slot->state == net::v6::address_state::preferred
               ? ""
               : "the host does not use the address";
  }

  network6 net{3};
  network6::host_type& server_host = net.add_host(1);
  network6::host_type& client_host = net.add_host(2, false);
  one_lease_server server;
  dhcp6::config config;
  io::cancel_source server_stop;
  fixed_buffer_pool<2048, 8> pool;
  vtr::testing::counting_frames frames;
  managed_adapter host{client_host.net};
  net::legacy::udp6_socket socket{*net::legacy::udp6_bind(client_host.net, dhcp6::client_port)};
  client6 client{socket, net.ex, host, client_host.net.mac(), pool, config, frames};
  unsigned runs = 0;
};

sweep_plan plan_of(duration length) {
  return {.length = length,
          .step = milliseconds(250),
          .bound = milliseconds(200), // a Reply under way, and the Release's
          .settle = seconds(40),
          .arrival = milliseconds(100)};
}

} // namespace

TEST_CASE("dhcp6: a stop at any moment gives the lease back, and the client runs again") {
  const auto r = net::testing::sweep_stops([] { return std::make_unique<swept6_world>(); },
                                           plan_of(seconds(12)));
  CHECK_EQ(r.failure, std::string());
}

namespace {
// Steps shorter than the link's latency, so that every message is on its way at some of the
// moments.
sweep_result slow_stops(one_lease_server script, duration length) {
  return net::testing::sweep_stops([&] { return std::make_unique<swept6_world>(script); },
                                   sweep_plan{.length = length,
                                              .step = milliseconds(10),
                                              .bound = milliseconds(200), // and the Release's Reply
                                              .settle = seconds(40),
                                              .arrival = milliseconds(100)});
}
bool asks(swept6_world& world) { // whether a Request goes out within 10 s
  return world.net.run_until([&] { return world.client.stats().requests == 1; }, seconds(10));
}
} // namespace

TEST_CASE("dhcp6: over a slow link a stop at any moment leaves nothing, between a Request and its "
          "Reply too") {
  CHECK_EQ(slow_stops({}, seconds(8)).failure, std::string());
}

TEST_CASE(
    "dhcp6: over a slow link a stop at any moment leaves nothing after NoBinding, whether the "
    "server then gives the same address or another") {
  for (const bool moves : {false, true})
    CHECK_EQ(slow_stops({.forgets = true, .moves = moves, .preferred = 10}, seconds(10)).failure,
             std::string());
}

TEST_CASE("dhcp6: a stop waits for a Reply for 1 s from when the Request was sent, and not at all "
          "with release_on_stop false") {
  for (const bool releases : {true, false}) {
    auto world = std::make_unique<swept6_world>();
    client6 client{world->socket, world->net.ex,
                   world->host,   world->client_host.net.mac(),
                   world->pool,   {.seed = {0x6468, 0x6336}, .release_on_stop = releases},
                   world->frames};
    net::testing::detail::swept_run run;
    struct {
      client6* it;
      task<void> run(io::cancel_token stop) { return it->run(stop); }
    } runs{&client};
    world->net.ex.spawn(net::testing::detail::watch_run(runs, run));
    REQUIRE(world->net.run_until([&] { return client.stats().requests == 1; }, seconds(10)));
    world->server.away = true;
    world->wait(milliseconds(300));
    run.stop.request_cancel();
    world->wait(milliseconds(1));
    CHECK_EQ(run.ended, !releases);
    world->wait(milliseconds(680));
    CHECK_EQ(run.ended, !releases);
    world->wait(milliseconds(30));
    CHECK(run.ended);
    CHECK_EQ(world->server.requests, 1u);
    CHECK_EQ(client.stats().releases, 0u);
  }
}

TEST_CASE("dhcp6: a link that returns while a stopped client waits for a Reply, or just before, "
          "costs no Release") {
  for (const bool before : {false, true}) {
    auto world = std::make_unique<swept6_world>();
    io::cancel_source stop;
    world->net.ex.spawn(world->run(stop.token()));
    REQUIRE(asks(*world));
    world->wait(milliseconds(20)); // the Request is on its way
    if (before)
      world->client.link_changed(true);
    world->wait(milliseconds(5));
    stop.request_cancel();
    world->wait(milliseconds(5));
    if (!before)
      world->client.link_changed(true);
    world->wait(seconds(1));
    CHECK_EQ(world->client.stats().releases, 1u);
    CHECK_EQ(world->left(), std::string());
    io::cancel_source again; // a run that asked for nothing yet releases nothing
    world->net.ex.spawn(world->run(again.token()));
    again.request_cancel();
    world->wait(seconds(1));
    CHECK_EQ(world->client.stats().releases, 1u);
  }
}

TEST_CASE("dhcp6: a stop while the lease is renewed, rebound or over leaves nothing") {
  sweep_plan plan = plan_of(seconds(60));
  plan.bound = milliseconds(18600); // the server is away: four Releases without a Reply
  const auto r = net::testing::sweep_stops(
      [] {
        auto world = std::make_unique<swept6_world>(one_lease_server{.preferred = 20, .valid = 40});
        world->net.w.at(instant{} + seconds(9), [&w = *world] { w.server.away = w.runs == 1; });
        return world;
      },
      plan);
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("dhcp6: a stop while a used address is found and declined leaves nothing") {
  const auto r = net::testing::sweep_stops(
      [] {
        auto world = std::make_unique<swept6_world>();
        VTR_ASSERT(world->server_host.net.add_ipv6_address(host_number(0x50), 64));
        return world;
      },
      plan_of(seconds(30)));
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("dhcp6: a link that returns, or a client told to start over, at any moment has a "
          "lease after") {
  for (const bool over : {false, true}) {
    const auto r = net::testing::sweep_events(
        [] {
          return std::make_unique<swept6_world>(one_lease_server{.preferred = 20, .valid = 40});
        },
        plan_of(seconds(40)),
        [over](swept6_world& world) {
          if (over)
            world.client.start_over();
          else
            world.client.link_changed(true);
        });
    CHECK_EQ(r.failure, std::string());
  }
}

TEST_CASE("dhcp6: a client without a buffer for ten seconds from any moment has a lease after") {
  std::vector<lease> held;
  const auto r = net::testing::sweep_events(
      [] { return std::make_unique<swept6_world>(one_lease_server{.preferred = 20, .valid = 40}); },
      plan_of(seconds(40)),
      [&](swept6_world& world) {
        held.clear();
        for (lease next = world.pool.try_acquire(); !next.empty();
             next = world.pool.try_acquire()) {
          held.push_back(std::move(next));
          VTR_ASSERT(held.size() <= 8);
        }
        world.net.w.at(world.net.w.now() + seconds(10), [&held] { held.clear(); });
      });
  CHECK_EQ(r.failure, std::string());
}

namespace {
task<void> run_and_catch(swept6_world& world, io::cancel_token stop, bool* ended, bool* threw) {
  *ended = *threw = false;
  try {
    // Through a pointer that Clang cannot see through, or it would elide the frame.
    task<void> (client6::* volatile run)(io::cancel_token) = &client6::run;
    co_await (world.client.*run)(stop);
  } catch (const out_of_space&) {
    *threw = true;
  }
  *ended = true;
}
} // namespace

TEST_CASE("dhcp6: a frame refused, whichever it is, ends the run and leaves no address; the "
          "client runs again") {
  bool refused = true;
  std::size_t nth = 0;
  for (; refused; ++nth) {
    REQUIRE(nth < 100);
    swept6_world world;
    world.frames.refuse_after = nth;
    world.frames.refusals = 1;
    io::cancel_source stop;
    bool ended = false, threw = false;
    world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
    world.wait(seconds(60)); // past a Renew
    refused = world.frames.refused != 0;
    CHECK_EQ(threw, refused);
    CHECK_EQ(ended, refused);
    if (refused) {
      CHECK(!world.has(host_number(0x50)));
      CHECK_EQ(world.frames.in_use(), 0u);
      world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
      world.wait(seconds(20));
      CHECK_EQ(world.works(), std::string());
    }
    stop.request_cancel();
    world.wait(seconds(1));
    CHECK(ended);
  }
  CHECK(nth >= 2); // the states' block; without elision each send's and receive's too
}

TEST_CASE("dhcp6: a server that gives a used address again and again is asked on the failure "
          "wait") {
  swept6_world world(one_lease_server{.insists = true});
  REQUIRE(world.server_host.net.add_ipv6_address(host_number(0x50), 64));
  io::cancel_source stop;
  bool ended = false, threw = false;
  world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
  world.wait(seconds(600));
  CHECK(world.server.declines >= 30u);
  CHECK(world.server.solicits <= 60u);
  CHECK(world.server.requests <= 60u);
  stop.request_cancel();
  world.wait(seconds(1));
  CHECK(ended);
}

TEST_CASE("dhcp6: a year of one-hour lifetimes, a link flap a week and a silent day a month, "
          "on one address") {
  swept6_world world(one_lease_server{.preferred = 1800, .valid = 3600});
  io::cancel_source stop;
  bool ended = false, threw = false;
  world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
  world.wait(seconds(20));
  REQUIRE(world.works().empty());
  for (int days = 1; days <= 365; ++days) {
    world.server.away = days % 30 == 0;
    if (days % 7 == 0)
      world.client.link_changed(true);
    world.wait(seconds(24 * 3600));
  }
  world.server.away = false;
  world.wait(seconds(4000)); // the longest wait between two Solicits
  CHECK_EQ(world.works(), std::string());
  CHECK_EQ(world.client.stats().expirations, 12u);
  CHECK(world.server.renews >= 340u * 95); // each quarter of an hour
  CHECK(world.server.renews <= 366u * 100);
  CHECK(world.server.solicits <= 12u * 40); // backed off to one an hour
  stop.request_cancel();
  world.wait(seconds(1));
  CHECK(ended);
}

namespace {
// A client whose run() the test stops, and how it then gives its address back.
struct returning_client {
  explicit returning_client(one_lease_server script, duration release_limit = seconds(20))
      : world(std::move(script), release_limit) {}
  void start() { world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw)); }
  bool bound() {
    return world.net.run_until([&] { return world.client.current() == dhcp6::state::bound; },
                               seconds(20));
  }
  // Whether `count` Releases and Declines have come to the server, heard or not.
  bool sees(std::size_t count) {
    return world.net.run_until([&] { return world.server.returns.size() >= count; }, seconds(20));
  }
  void stop_now() {
    stopped = world.net.w.now();
    stop.request_cancel();
  }
  // How long after stop_now() the run ended.
  duration end() {
    REQUIRE(world.net.run_until([&] { return ended; }, seconds(30)));
    return world.net.w.now() - stopped;
  }
  swept6_world world;
  io::cancel_source stop;
  instant stopped{};
  bool ended = false, threw = false;
};

// That `got` is one exchange of RFC 8415 15 with an IRT of 1 s: one transaction, a timeout that
// doubles, each a tenth more or less, and the time since the first message in every one.
void check_exchange(std::span<const one_lease_server::returned> got) {
  duration low = milliseconds(900), high = milliseconds(1100);
  for (std::size_t i = 1; i < got.size(); ++i) {
    const duration timeout = got[i].at - got[i - 1].at;
    CHECK(timeout >= low);
    CHECK(timeout <= high);
    low = duration{timeout.ns / 10 * 19};
    high = duration{timeout.ns / 10 * 21};
    CHECK_EQ(got[i].head, got[0].head);
    CHECK(got[i].address == got[0].address);
    CHECK_EQ(std::int64_t{got[i].elapsed}, (got[i].at - got[0].at).ns / 10'000'000);
  }
}
} // namespace

TEST_CASE("dhcp6: a stopped client sends its Release four times, a second and then twice as long "
          "apart, when no Reply comes, and ends after 18.5 s at most") {
  returning_client it({.deaf = 100});
  it.start();
  REQUIRE(it.bound());
  it.stop_now();
  const duration took = it.end();
  CHECK(took >= seconds(12));
  CHECK(took <= milliseconds(18500));
  const auto& got = it.world.server.returns;
  REQUIRE(got.size() == 4u);
  check_exchange(got);
  for (const auto& one : got) {
    CHECK(one.type == mt::release);
    CHECK(one.address == host_number(0x50));
    CHECK(one.source.is_link_local());
  }
  CHECK_EQ(it.world.client.stats().releases, 4u);
  it.world.wait(seconds(60));
  CHECK_EQ(got.size(), 4u);
}

TEST_CASE("dhcp6: the address leaves the interface before its Release goes out, and nothing "
          "brings it back or cuts the Release short") {
  returning_client it({.deaf = 3});
  it.start();
  REQUIRE(it.bound());
  REQUIRE(it.world.has(host_number(0x50)));
  it.stop_now();
  it.world.wait(milliseconds(1));
  CHECK_EQ(it.world.server.returns.size(), 0u); // the link takes 40 ms
  CHECK(!it.world.has(host_number(0x50)));
  CHECK(!it.world.client.bound());
  CHECK(it.world.client.current() == dhcp6::state::returning);
  for (std::size_t count = 1; count <= 4; ++count) {
    REQUIRE(it.sees(count));
    CHECK(!it.world.has(host_number(0x50)));
    it.world.client.link_changed(true);
    it.world.client.start_over();
    it.world.client.mode_changed();
  }
  check_exchange(it.world.server.returns);
  (void)it.end();
  CHECK_EQ(it.world.left(), std::string());
}

TEST_CASE("dhcp6: a Reply ends the Release, whichever message it answers and whatever its "
          "status") {
  for (const auto verdict :
       {dhcp6::status::success, dhcp6::status::no_binding, dhcp6::status::unspec_fail})
    for (const unsigned lost : {0u, 1u, 3u}) {
      returning_client it({.deaf = lost, .verdict = verdict});
      it.start();
      REQUIRE(it.bound());
      it.stop_now();
      (void)it.end();
      REQUIRE(it.world.server.returns.size() == lost + 1);
      CHECK(it.world.net.w.now() - it.world.server.returns.back().at <= milliseconds(50));
      CHECK_EQ(it.world.left(), std::string());
    }
}

TEST_CASE("dhcp6: a Reply that comes after the Release was sent again ends it") {
  returning_client it({});
  it.start();
  REQUIRE(it.bound());
  it.world.net.seg.config().latency = milliseconds(700); // 1.4 s for a round trip
  it.stop_now();
  const duration took = it.end();
  CHECK(took >= milliseconds(1390));
  CHECK(took <= milliseconds(1410));
  CHECK_EQ(it.world.client.stats().releases, 2u);
}

TEST_CASE("dhcp6: release_limit ends a stopped client's Release at that time") {
  for (const auto& [limit, sent] :
       {std::pair{seconds(0), 0u}, {milliseconds(500), 1u}, {milliseconds(2000), 2u}}) {
    returning_client it({.deaf = 100}, limit);
    it.start();
    REQUIRE(it.bound());
    it.stop_now();
    const duration took = it.end();
    CHECK(took >= limit);
    CHECK(took <= limit + milliseconds(1));
    it.world.wait(seconds(1));
    CHECK_EQ(it.world.server.returns.size(), std::size_t{sent});
    CHECK(!it.world.has(host_number(0x50)));
  }
}

TEST_CASE("dhcp6: a Decline goes out until its Reply, four times at most, and release_limit does "
          "not bind it while the client runs") {
  for (const unsigned lost : {2u, 100u}) {
    returning_client it({.deaf = lost}, milliseconds(500));
    REQUIRE(it.world.server_host.net.add_ipv6_address(host_number(0x50), 64));
    it.start();
    REQUIRE(it.sees(1));
    const std::size_t want = lost == 2 ? 3 : 4;
    const std::size_t solicits = it.world.server.solicits;
    for (std::size_t count = 1; count <= want; ++count) {
      REQUIRE(it.sees(count));
      CHECK(!it.world.has(host_number(0x50)));
      it.world.client.mode_changed(); // what it owes does not depend on the router
    }
    const auto& got = it.world.server.returns;
    check_exchange(got);
    CHECK(got[0].type == mt::decline);
    CHECK(got[0].source.is_link_local());
    REQUIRE(
        it.world.net.run_until([&] { return it.world.server.solicits > solicits; }, seconds(60)));
    CHECK_EQ(got.size(), want);
    CHECK(it.world.net.w.now() - got.back().at >= seconds(10)); // the failure wait
    it.stop_now();
    (void)it.end();
  }
}

TEST_CASE("dhcp6: a stop during a Decline, or during the Release of an address that the host has "
          "no place for, sends it until its Reply") {
  for (const bool declined : {true, false}) {
    returning_client it({.deaf = 2});
    auto& host = it.world.client_host.net;
    if (declined) {
      REQUIRE(it.world.server_host.net.add_ipv6_address(host_number(0x50), 64));
    } else {
      it.world.wait(seconds(2)); // its link-local address is ready
      std::uint16_t filler = 0xf0;
      while (host.add_ipv6_address(host_number(filler), 64))
        REQUIRE(++filler < 0x120); // a table without an end would hang the test
    }
    it.start();
    REQUIRE(it.sees(1));
    it.stop_now();
    (void)it.end();
    const auto& got = it.world.server.returns;
    REQUIRE(got.size() == 3u);
    for (const auto& one : got) {
      CHECK(one.type == (declined ? mt::decline : mt::release));
      CHECK(one.address == host_number(0x50));
    }
    CHECK_EQ(it.world.left(), std::string());
  }
}

TEST_CASE("dhcp6: a link that returns while an address is given back ends that, and the client "
          "solicits at once") {
  returning_client it({.deaf = 100});
  REQUIRE(it.world.server_host.net.add_ipv6_address(host_number(0x50), 64));
  it.start();
  REQUIRE(it.sees(1));
  const std::size_t solicits = it.world.server.solicits;
  it.world.client.link_changed(true);
  REQUIRE(it.world.net.run_until([&] { return it.world.server.solicits > solicits; },
                                 milliseconds(1100)));
  CHECK_EQ(it.world.server.returns.size(), 1u);
  it.stop_now(); // nothing is owed any more, and nothing was given yet
  CHECK(it.end() <= milliseconds(1));
}
