// dhcp_test: the client against a server that refuses what it asks for (DHCPNAK), once or
// always, against one that gives an address no host may have, and against one that is away.
// It starts over, never so often that it floods the network; it keeps the address it
// remembers until it is refused or replaced, gives back what it was given, and counts what
// it could not send or use.
#include <vtr/net/testing/sim_network.hpp>

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <optional>
#include <vector>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
constexpr io::ipv4_address mask_24 = io::ipv4_address::from_octets(255, 255, 255, 0);

struct refusing_server {
  unsigned naks = 0;    // how many REQUESTs it refuses, from now on
  unsigned refused = 0; // how many it has
  io::ipv4_address id = addr(1);
  io::ipv4_address offers = addr(50);
  std::optional<io::ipv4_address> acks = {}; // the ACK's address, if not the one asked for
  std::optional<io::ipv4_address> mask = mask_24;
  std::optional<io::ipv4_address> ack_mask = {}; // the ACK's mask, when it is another
  std::uint32_t lease_seconds = 120;
  bool away = false;                                  // it hears and does not answer
  bool grants_wishes = false;                         // offers what the DISCOVER asks for
  std::vector<instant> discovers = {}, requests = {}; // when each arrived
  std::vector<io::ipv4_address> wishes = {};          // each DISCOVER's option 50, or any()
  std::vector<io::ipv4_address> released = {}, declined = {};

  std::uint32_t write_reply(std::span<std::byte> out, const dhcp::message& to) {
    std::ranges::fill(out.first(300), std::byte{});
    const bool offer = to.type == dhcp::message_type::discover;
    dhcp::message_type type = offer ? dhcp::message_type::offer : dhcp::message_type::ack;
    if (!offer && naks > 0) {
      --naks;
      ++refused;
      type = dhcp::message_type::nak;
    }
    const io::ipv4_address asked = to.requested.value_or(to.ciaddr);
    const io::ipv4_address offered = grants_wishes && !asked.is_any() ? asked : offers;
    const io::ipv4_address given = offer ? offered : acks.value_or(asked);
    const auto mask_of_reply = offer || !ack_mask ? mask : ack_mask;
    out[0] = std::byte{2};
    out[1] = std::byte{1};
    out[2] = std::byte{6};
    store_be32(out.data() + 4, to.xid);
    store_be32(out.data() + 16, given.value);
    std::memcpy(out.data() + 28, to.chaddr.bytes.data(), to.chaddr.bytes.size());
    store_be32(out.data() + 236, dhcp::magic_cookie);
    std::byte* at = out.data() + 240;
    *at++ = std::byte{53};
    *at++ = std::byte{1};
    *at++ = static_cast<std::byte>(type);
    const auto number = [&at](std::uint8_t code, std::uint32_t value) {
      *at++ = std::byte{code};
      *at++ = std::byte{4};
      store_be32(at, value);
      at += 4;
    };
    number(54, id.value);
    number(51, lease_seconds);
    if (mask_of_reply)
      number(1, mask_of_reply->value);
    *at = std::byte{255};
    return 300;
  }
};

task<void> serve(net::stack& st, refusing_server& server, io::cancel_token stop) {
  auto socket = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  while (!stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), stop);
    if (!got.status)
      co_return;
    const auto message = dhcp::parse(got.buffer.bytes());
    if (!message || message->server_id.value_or(server.id) != server.id)
      continue; // or it is another server's
    if (message->type == dhcp::message_type::discover) {
      server.discovers.push_back(st.now());
      server.wishes.push_back(message->requested.value_or(io::ipv4_address::any()));
    } else if (message->type == dhcp::message_type::request) {
      server.requests.push_back(st.now());
    } else {
      if (message->type == dhcp::message_type::release)
        server.released.push_back(message->ciaddr);
      else if (message->type == dhcp::message_type::decline)
        server.declined.push_back(message->requested.value_or(io::ipv4_address::any()));
      continue;
    }
    if (server.away)
      continue;
    lease out = pool.try_acquire();
    out.commit(server.write_reply(out.spare(), *message));
    (void)co_await socket.send_to(std::move(out),
                                  {io::ipv4_address::broadcast(), dhcp::client_port});
  }
}

struct slot_store {
  std::optional<dhcp::stored_lease>* slot;
  std::optional<dhcp::stored_lease> load() noexcept { return *slot; }
  void save(const dhcp::stored_lease& kept) noexcept { *slot = kept; }
  void clear() noexcept { slot->reset(); }
};

// The stack's socket, whose receives throw once `*broken` is set.
struct breaking_socket : net::legacy::udp_socket {
  bool* broken;
  auto receive_from(lease into, io::cancel_token until) {
    if (*broken)
      raise<io_failure>(errc::io_failure);
    return net::legacy::udp_socket::receive_from(std::move(into), until);
  }
};

// The server at 10.0.0.1 and a running client on a host without an address, with `stored`
// as the lease it remembers.
struct refusal_world {
  explicit refusal_world(refusing_server script = {}, std::optional<dhcp::stored_lease> stored = {},
                         duration initial_delay_max = {}, bool releases = true)
      : server(std::move(script)), slot(stored), initial_delay(initial_delay_max),
        release_on_stop(releases) {
    network.ex.spawn(serve(server_host.net, server, server_stop.token()));
    network.ex.spawn(run_client(stop.token()));
  }
  task<void> run_client(io::cancel_token until) {
    try {
      co_await client.run(until);
    } catch (const io_failure&) {
      client_threw = true;
    }
    client_ended = true;
  }
  refusal_world(const refusal_world&) = delete;
  refusal_world& operator=(const refusal_world&) = delete;
  ~refusal_world() {
    VTR_ASSERT(ends(seconds(10)));
    server_stop.request_cancel();
    run(milliseconds(10));
  }
  void run(duration time) {
    (void)network.run_until([] { return false; }, time);
  }
  // Stops the client; whether its run() then ends within `limit`.
  bool ends(duration limit) {
    stop.request_cancel();
    const bool ended = network.run_until([&] { return client_ended; }, limit);
    run(milliseconds(10)); // what it sent last arrives
    return ended;
  }
  bool reaches(dhcp::state wanted, duration limit) {
    return network.run_until([&] { return client.current() == wanted; }, limit);
  }
  bool discovers(std::size_t count, duration limit) {
    return network.run_until([&] { return server.discovers.size() >= count; }, limit);
  }
  bool refusals(unsigned count, duration limit) {
    return network.run_until([&] { return server.refused >= count; }, limit);
  }
  bool binds(duration limit) {
    return network.run_until([&] { return client.current() == dhcp::state::bound; }, limit);
  }
  // From the last REQUEST, which was refused, to the DISCOVER that has just come.
  [[nodiscard]] duration pause() const { return server.discovers.back() - server.requests.back(); }
  [[nodiscard]] io::ipv4_address address() const { return client_host.net.interface().address; }

  net::testing::sim_network network{9};
  net::testing::sim_host& server_host = network.add_host(1);
  net::testing::sim_host& client_host = network.add_host(2, false);
  refusing_server server;
  std::optional<dhcp::stored_lease> slot;
  duration initial_delay;
  bool release_on_stop;
  fixed_buffer_pool<2048, 8> pool;
  bool broken = false;
  breaking_socket socket{*net::legacy::udp_bind(client_host.net, dhcp::client_port), &broken};
  net::dhcp_host_adapter host{client_host.net};
  io::cancel_source stop, server_stop;
  bool client_ended = false, client_threw = false;
  dhcp::client<breaking_socket, exec::executor, net::dhcp_host_adapter, slot_store> client{
      socket,
      network.ex,
      host,
      client_host.net.mac(),
      pool,
      {.seed = random::key{0x6e61, 0x6b},
       .initial_delay_max = initial_delay,
       .release_on_stop = release_on_stop},
      slot_store{&slot}};
};

constexpr unsigned always = 1'000'000;
} // namespace

TEST_CASE("dhcp: a server that refuses every request is asked on the backoff, not in a loop") {
  refusal_world world({.naks = always});
  world.run(seconds(60));
  // At 0 s, at once after the first NAK, then 4, 8, 16 and 32 s later, each +/- 1 s.
  REQUIRE(world.server.discovers.size() <= 6);
  CHECK(world.server.discovers.size() >= 5);
  world.run(seconds(3600));
  CHECK(world.server.discovers.size() <= 6 + 60);
  CHECK(world.server.discovers.size() >= 6 + 50); // it goes on asking, 64 s apart
  CHECK(!world.client_host.net.interface().configured());
}

TEST_CASE("dhcp: after the first NAK the client starts over at once, after the second it waits") {
  refusal_world world({.naks = 2});
  REQUIRE(world.discovers(2, seconds(10)));
  CHECK(world.pause() < milliseconds(10));
  REQUIRE(world.discovers(3, seconds(10)));
  CHECK(world.pause() >= seconds(3));
  CHECK(world.pause() <= seconds(5));
  CHECK(world.binds(seconds(20)));
}

TEST_CASE("dhcp: a bound address makes the next NAK a first one again") {
  refusal_world world({.naks = 3});
  REQUIRE(world.binds(seconds(60)));
  world.server.naks = 2; // the renewal, and the request after it
  const std::size_t before = world.server.discovers.size();
  REQUIRE(world.refusals(4, seconds(100)));
  REQUIRE(world.discovers(before + 1, seconds(10)));
  CHECK(world.pause() < milliseconds(10));
  REQUIRE(world.discovers(before + 2, seconds(10)));
  CHECK(world.pause() >= seconds(3)); // and from the start of the backoff
  CHECK(world.pause() <= seconds(5));
}

TEST_CASE("dhcp: a NAK to a stored lease counts as the first") {
  refusal_world world({.naks = 2}, dhcp::stored_lease{addr(77), addr(1)});
  REQUIRE(world.discovers(1, seconds(10)));
  CHECK(world.pause() < milliseconds(10));
  REQUIRE(world.discovers(2, seconds(10)));
  CHECK(world.pause() >= seconds(3));
}

TEST_CASE("dhcp: a returning link ends the wait after a NAK, and the next NAK goes on with it") {
  refusal_world world({.naks = always});
  REQUIRE(world.refusals(3, seconds(10))); // the next wait is of 8 s
  world.run(seconds(1));
  const std::size_t before = world.server.discovers.size();
  world.client.link_changed(true);
  world.run(milliseconds(100));
  CHECK_EQ(world.server.discovers.size(), before + 1);
  world.run(seconds(14)); // refused again: 16 s now
  CHECK_EQ(world.server.discovers.size(), before + 1);
}

TEST_CASE("dhcp: a returning link ends the initial delay, and one DISCOVER goes at once") {
  refusal_world world({}, {}, seconds(3600));
  world.run(seconds(5));
  REQUIRE(world.server.discovers.empty());
  world.client.link_changed(true);
  world.run(milliseconds(10));
  CHECK_EQ(world.server.discovers.size(), 1u);
  CHECK(world.binds(seconds(20)));
  CHECK_EQ(world.server.discovers.size(), 1u);
}

TEST_CASE("dhcp: a stop ends the wait after a NAK") {
  refusal_world world({.naks = always});
  REQUIRE(world.refusals(3, seconds(10)));
  world.stop.request_cancel();
  CHECK(world.network.run_until([&] { return world.network.ex.stats().live_tasks == 1; },
                                milliseconds(100))); // the server's is left
}

namespace {
// The address a client has after half a minute, with `server`.
io::ipv4_address given(const refusing_server& server) {
  refusal_world world(server);
  world.run(seconds(30));
  return world.address();
}
io::ipv4_address prefix(unsigned length) {
  return {length == 0 ? 0 : 0xffffffffu << (32 - length)};
}
} // namespace

TEST_CASE("dhcp: an offer of an address that no host may have is ignored (RFC 1122 3.2.1.3)") {
  const auto ip = io::ipv4_address::from_octets;
  for (const auto address :
       {ip(127, 0, 0, 1), ip(127, 255, 255, 254), ip(224, 0, 0, 1), io::ipv4_address::broadcast(),
        io::ipv4_address::any(), ip(0, 255, 255, 254)}) {
    refusal_world world({.offers = address, .mask = prefix(32)}); // so the mask allows it
    world.run(seconds(30));
    CHECK(world.server.requests.empty());
    CHECK(world.address().is_any());
    CHECK(world.server.discovers.size() <= 4); // on the backoff
  }
  for (const auto address : {ip(1, 0, 0, 0), ip(126, 255, 255, 255), ip(128, 0, 0, 0)})
    CHECK(given({.offers = address, .mask = prefix(32)}) == address);
}

TEST_CASE("dhcp: an offer without a mask is judged by the /24 that the lease would have") {
  const auto ip = io::ipv4_address::from_octets;
  CHECK(given({.offers = ip(10, 0, 7, 0), .mask = {}}).is_any());
  CHECK(given({.offers = ip(10, 0, 7, 255), .mask = {}}).is_any());
  CHECK(given({.offers = ip(10, 0, 7, 1), .mask = {}}) == ip(10, 0, 7, 1));
  CHECK(given({.offers = ip(10, 0, 7, 254), .mask = {}}) == ip(10, 0, 7, 254));
}

TEST_CASE("dhcp: when one server offers an address no host may have, another's offer wins") {
  refusal_world world({.offers = addr(255)});
  refusing_server good{.id = addr(3), .offers = addr(60)};
  io::cancel_source stop_good;
  world.network.ex.spawn(serve(world.network.add_host(3).net, good, stop_good.token()));
  CHECK(world.binds(seconds(20)));
  CHECK(world.address() == addr(60));
  CHECK_EQ(good.discovers.size(), 1u); // the first DISCOVER that reached both was enough
  CHECK_EQ(world.server.discovers.back().ns, good.discovers.back().ns);
  CHECK(world.server.requests.empty());
  stop_good.request_cancel();
  world.run(milliseconds(10));
}

TEST_CASE("dhcp: an offer of the network's own address or its broadcast address is ignored") {
  const auto ip = io::ipv4_address::from_octets;
  for (const unsigned length : {8u, 24u, 30u}) {
    const std::uint32_t hosts = ~prefix(length).value;
    const std::uint32_t network = ip(10, 0, 0, 0).value;
    CHECK(given({.offers = {network}, .mask = prefix(length)}).is_any());
    CHECK(given({.offers = {network | hosts}, .mask = prefix(length)}).is_any());
    CHECK(given({.offers = {network | (hosts - 1)}, .mask = prefix(length)}).value ==
          (network | (hosts - 1)));
  }
}

TEST_CASE("dhcp: on a /31 and a /32 every address is a host's (RFC 3021)") {
  const auto ip = io::ipv4_address::from_octets;
  for (const auto address : {ip(10, 0, 0, 50), ip(10, 0, 0, 51)}) {
    CHECK(given({.offers = address, .mask = prefix(31)}) == address);
    CHECK(given({.offers = address, .mask = prefix(32)}) == address);
  }
}

TEST_CASE("dhcp: an ACK that changes the offer to an address no host may have is no lease") {
  const auto ip = io::ipv4_address::from_octets;
  for (const auto address : {ip(127, 0, 0, 1), ip(10, 0, 0, 0), ip(10, 0, 0, 255)}) {
    refusal_world world({.acks = address});
    world.run(seconds(30));
    CHECK(world.address().is_any());
    CHECK(world.server.requests.size() >= 2);
    CHECK(world.server.requests.size() <= 4); // on the backoff
  }
  // The address asked for, under a mask that makes it the broadcast address: 10.0.0.51/30.
  CHECK(given({.offers = addr(51), .ack_mask = prefix(30)}).is_any());
}

TEST_CASE("dhcp: a renewal under a mask that spoils the address leaves the lease as it was") {
  refusal_world world({.offers = addr(51)});
  REQUIRE(world.binds(seconds(20)));
  world.server.ack_mask = prefix(30);
  const std::size_t before = world.server.requests.size();
  REQUIRE(
      world.network.run_until([&] { return world.server.requests.size() > before; }, seconds(100)));
  world.run(seconds(1));
  CHECK(world.address() == addr(51));
  CHECK_EQ(world.client_host.net.interface().prefix_length, 24);
  world.run(seconds(120)); // nothing extended it
  CHECK(world.client.stats().expirations >= 1);
}

// --- the address it remembers ------------------------------------------------------------

namespace {
const dhcp::stored_lease remembered{addr(77), addr(1)};
} // namespace

TEST_CASE("dhcp: an address that no server confirms is kept, and asked for in each DISCOVER") {
  refusal_world world({.away = true, .grants_wishes = true}, remembered);
  REQUIRE(world.discovers(3, seconds(120))); // after a minute of asking for it (INIT-REBOOT)
  REQUIRE(world.slot.has_value());           // a power cut now loses nothing
  CHECK(world.slot->address == addr(77));
  CHECK(world.address().is_any()); // it is not used
  for (const auto& wish : world.server.wishes)
    CHECK(wish == addr(77));
  world.server.away = false;
  REQUIRE(world.binds(seconds(100)));
  CHECK(world.address() == addr(77));
  CHECK(world.slot.has_value());
}

TEST_CASE("dhcp: a server that gives another address than the remembered one replaces it") {
  refusal_world world({.away = true}, remembered);
  REQUIRE(world.discovers(1, seconds(120)));
  world.server.away = false; // it offers .50, whatever it is asked for
  REQUIRE(world.binds(seconds(100)));
  CHECK(world.address() == addr(50));
  REQUIRE(world.slot.has_value());
  CHECK(world.slot->address == addr(50));
}

TEST_CASE("dhcp: a refused address is remembered no longer, whichever request it was for") {
  for (const bool away_first : {false, true}) {
    refusal_world world({.naks = 1, .away = away_first, .grants_wishes = true}, remembered);
    if (away_first) {
      REQUIRE(world.discovers(1, seconds(120)));
      world.server.away = false;
    }
    REQUIRE(world.refusals(1, seconds(100)));
    world.run(milliseconds(10));
    CHECK(!world.slot.has_value());
    CHECK(world.server.wishes.back().is_any());
    CHECK(world.binds(seconds(20)));
    CHECK(world.address() == addr(50));
  }
}

TEST_CASE("dhcp: a remembered address that another host uses is declined and asked for no more") {
  refusal_world world({.grants_wishes = true}, remembered);
  world.network.add_host(77);
  REQUIRE(world.discovers(1, seconds(60)));
  CHECK(world.server.declined == std::vector{addr(77)});
  CHECK(!world.slot.has_value());
  CHECK(world.server.wishes.back().is_any());
  CHECK(world.binds(seconds(20)));
}

TEST_CASE("dhcp: a stop while it asks for its remembered address keeps it, and releases nothing") {
  for (const auto at : {dhcp::state::rebooting, dhcp::state::selecting}) {
    refusal_world world({.away = true}, remembered);
    REQUIRE(world.reaches(at, seconds(120)));
    CHECK(world.ends(milliseconds(10)));
    CHECK(world.server.released.empty());
    CHECK(world.slot.has_value());
  }
}

TEST_CASE("dhcp: a client told to start over forgets its address, whatever it was doing") {
  using enum dhcp::state;
  for (const auto at : {rebooting, probing, bound, renewing}) {
    refusal_world world({.away = at == rebooting, .grants_wishes = true},
                        at == rebooting ? std::optional(remembered) : std::nullopt);
    if (at == renewing) {
      REQUIRE(world.binds(seconds(20)));
      world.server.away = true;
    }
    REQUIRE(world.reaches(at, seconds(100)));
    const std::size_t before = world.server.discovers.size();
    world.server.away = false; // another network's, which offers .60
    world.server.offers = addr(60);
    world.client.start_over();
    world.run(milliseconds(10));
    CHECK(world.address().is_any());
    CHECK(!world.slot.has_value());
    CHECK_EQ(world.server.discovers.size(), before + 1);
    CHECK(world.server.wishes.back().is_any());
    CHECK(world.binds(seconds(20)));
    CHECK(world.address() == addr(60));
    CHECK(world.server.released.empty());
    CHECK_EQ(world.client.stats().addresses_lost, 0u);
  }
}

TEST_CASE("dhcp: an answer that has come already does not bring back a forgotten address") {
  bool taken = false;
  for (unsigned step = 0; !taken; ++step) { // each one from the renewal to its answer's end
    refusal_world world;
    REQUIRE(world.binds(seconds(20)));
    const std::size_t before = world.server.requests.size();
    unsigned steps = 0;
    REQUIRE(world.network.run_until(
        [&] { return world.server.requests.size() > before && steps++ == step; }, seconds(100)));
    taken = world.client.stats().acks > 1;
    world.client.start_over();
    world.run(milliseconds(10));
    CHECK(world.address().is_any());
    CHECK_EQ(world.server.discovers.size(), 2u);
  }
}

TEST_CASE("dhcp: what a client was told before a run does not disturb it") {
  for (const bool running : {true, false}) { // as it is stopped, or after that
    refusal_world world;
    REQUIRE(world.binds(seconds(20)));
    if (running)
      world.client.start_over();
    REQUIRE(world.ends(seconds(1)));
    if (!running)
      world.client.start_over();
    const std::size_t before = world.server.discovers.size();
    world.client_ended = false;
    io::cancel_source again;
    world.network.ex.spawn(world.run_client(again.token()));
    CHECK(world.binds(seconds(20)));
    CHECK_EQ(world.server.discovers.size(), before + 1);
    again.request_cancel();
    CHECK(world.ends(seconds(1)));
  }
}

TEST_CASE("dhcp: a client that runs again after a stop starts as the first time, and asks for "
          "its address only if it kept it") {
  for (const bool releases : {true, false}) {
    for (int quarters = 0; quarters < 60; ++quarters) { // stopped at each of these seconds / 4
      refusal_world world({}, {}, {}, releases);
      world.run(milliseconds(250) * quarters);
      REQUIRE(world.ends(seconds(8)));
      const std::size_t before = world.server.discovers.size();
      const bool kept = world.slot.has_value();
      world.client_ended = false;
      io::cancel_source again;
      world.network.ex.spawn(world.run_client(again.token()));
      CHECK(world.binds(seconds(20)));
      CHECK_EQ(world.server.discovers.size(), before + (kept ? 0 : 1)); // INIT-REBOOT for it
      CHECK(kept || world.server.wishes.back().is_any());
      CHECK_EQ(world.client.stats().expirations, 0u); // nor does it take up the old lease
      again.request_cancel();
      CHECK(world.ends(seconds(8)));
    }
  }
}

// --- what it gives back ------------------------------------------------------------------

TEST_CASE("dhcp: a stop while the address is checked ends the check, then releases it") {
  refusal_world world;
  REQUIRE(world.reaches(dhcp::state::probing, seconds(10)));
  world.stop.request_cancel();
  world.run(milliseconds(500));
  CHECK(world.address().is_any()); // an address is not used before its check has ended
  CHECK(world.ends(seconds(8)));
  CHECK(world.server.released == std::vector{addr(50)});
  CHECK_EQ(world.client.stats().releases, 1u);
  CHECK(world.server.declined.empty());
  CHECK(world.address().is_any());
}

TEST_CASE("dhcp: a stop while an address that another host uses is checked declines it") {
  refusal_world world;
  world.network.add_host(50);
  REQUIRE(world.reaches(dhcp::state::probing, seconds(10)));
  CHECK(world.ends(seconds(8)));
  CHECK(world.server.declined == std::vector{addr(50)});
  CHECK(world.server.released.empty());
  CHECK_EQ(world.server.discovers.size(), 1u);
}

TEST_CASE("dhcp: a client that is not to release at a stop ends its check at once") {
  refusal_world world({}, {}, {}, false);
  REQUIRE(world.reaches(dhcp::state::probing, seconds(10)));
  CHECK(world.ends(milliseconds(10)));
  world.run(seconds(8));
  CHECK(world.server.released.empty());
}

TEST_CASE("dhcp: a release that could not be sent is not counted, and its address is kept") {
  refusal_world world;
  REQUIRE(world.binds(seconds(20)));
  std::vector<lease> held;
  for (lease next = world.pool.try_acquire(); !next.empty(); next = world.pool.try_acquire())
    held.push_back(std::move(next));
  CHECK(world.ends(seconds(1)));
  CHECK(world.server.released.empty());
  CHECK_EQ(world.client.stats().releases, 0u);
  CHECK_EQ(world.client.stats().send_no_buffer, 1u);
  CHECK(world.slot.has_value()); // the server holds it for this client yet
  CHECK(world.address().is_any());
}

TEST_CASE("dhcp: an exception that ends the client leaves the interface without an address") {
  refusal_world world;
  REQUIRE(world.binds(seconds(20)));
  world.broken = true; // the renewal's receive throws
  REQUIRE(world.network.run_until([&] { return world.client_ended; }, seconds(100)));
  CHECK(world.client_threw);
  CHECK(world.address().is_any());
  CHECK(world.server.released.empty());
  CHECK(world.slot.has_value());   // to be asked for when a program runs the client again
  world.client.link_changed(true); // no run() to tell
  world.broken = world.client_ended = false;
  world.network.ex.spawn(world.run_client(world.stop.token()));
  CHECK(world.binds(seconds(20)));
  CHECK(world.address() == addr(50));
}

// --- what it counts ----------------------------------------------------------------------

TEST_CASE("dhcp: an ACK that gives no lease is counted, whatever the request was for") {
  refusal_world world({.acks = io::ipv4_address::broadcast()}, remembered);
  world.run(milliseconds(100));
  CHECK_EQ(world.client.stats().unusable_acks, 1u); // INIT-REBOOT
  REQUIRE(world.discovers(1, seconds(120)));
  world.run(milliseconds(100));
  CHECK_EQ(world.client.stats().unusable_acks, world.server.requests.size());
  world.server.acks.reset();
  REQUIRE(world.binds(seconds(100)));
  const auto before = world.client.stats().unusable_acks;
  world.server.acks = addr(60); // a renewal that names another address
  const std::size_t requests = world.server.requests.size();
  REQUIRE(world.network.run_until([&] { return world.server.requests.size() > requests; },
                                  seconds(100)));
  world.run(milliseconds(100));
  CHECK_EQ(world.client.stats().unusable_acks, before + 1);
  CHECK(world.address() == addr(50));
}
