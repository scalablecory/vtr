// dhcp_test: the client against a server whose lease time, T1 or T2 are too short to work
// with: how soon it renews, what a lease of a few seconds is worth, and that no such value
// makes it ask without a pause. And what a connection sees when its address's lease ends.
#include <vtr/net/testing/sim_network.hpp>

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
struct lease_times {
  std::uint32_t lease = 120;
  std::optional<std::uint32_t> t1, t2; // sent when set, zero too
};

// Grants 10.0.0.50 to whoever asks, for `times`.
struct timed_server {
  lease_times times;
  bool naks_renewals = false;
  bool ignores_renewals = false;            // a REQUEST from a bound address gets no answer
  std::vector<instant> discovers, requests; // when each arrived; renewals are requests
  io::cancel_source stop;

  std::uint32_t write_reply(std::span<std::byte> out, const dhcp::message& to) const {
    std::ranges::fill(out.first(300), std::byte{});
    out[0] = std::byte{2};
    out[1] = std::byte{1};
    out[2] = std::byte{6};
    store_be32(out.data() + 4, to.xid);
    store_be32(out.data() + 16, addr(50).value);
    std::memcpy(out.data() + 28, to.chaddr.bytes.data(), to.chaddr.bytes.size());
    store_be32(out.data() + 236, dhcp::magic_cookie);
    dhcp::message_type type = dhcp::message_type::ack;
    if (to.type == dhcp::message_type::discover)
      type = dhcp::message_type::offer;
    else if (naks_renewals && !to.ciaddr.is_any())
      type = dhcp::message_type::nak;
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
    number(54, addr(1).value);
    number(51, times.lease);
    if (times.t1)
      number(58, *times.t1);
    if (times.t2)
      number(59, *times.t2);
    *at = std::byte{255};
    return 300;
  }
};

task<void> serve(net::stack& st, timed_server& server) {
  auto socket = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  while (!server.stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), server.stop.token());
    if (!got.status)
      co_return;
    const auto message = dhcp::parse(got.buffer.bytes());
    if (!message)
      continue;
    if (message->type == dhcp::message_type::discover)
      server.discovers.push_back(st.now());
    else if (message->type == dhcp::message_type::request)
      server.requests.push_back(st.now());
    else
      continue;
    if (server.ignores_renewals && !message->ciaddr.is_any())
      continue;
    lease out = pool.try_acquire();
    out.commit(server.write_reply(out.spare(), *message));
    (void)co_await socket.send_to(std::move(out),
                                  {io::ipv4_address::broadcast(), dhcp::client_port});
  }
}

// What the client said it waits on (dhcp::wait_host): the wait, when it was told and the
// time left then; `ended` when a waited() came after it.
struct seen_wait {
  dhcp::wait::on what;
  instant at;
  duration left;
  bool ended = false;
};

// The stack's adapter, counting the leases it is given: one that is taken back in the same
// step is not seen from outside. It follows the exchange too (dhcp::state_host): each change
// as "from>to address binds", the binds counted when it came; and its waits.
struct counting_host : net::dhcp_host_adapter {
  using dhcp_host_adapter::dhcp_host_adapter;
  unsigned binds = 0;
  std::vector<std::string> changes;
  std::vector<seen_wait> waits;
  const exec::executor* clock = nullptr; // the client's timers, for the time a wait is told
  void waiting(const dhcp::wait& w) noexcept {
    const instant now = clock->now();
    waits.push_back({w.what, now, w.until - now});
  }
  void waited() noexcept {
    if (!waits.empty())
      waits.back().ended = true;
  }
  void bind(const dhcp::lease_info& lease) noexcept {
    ++binds;
    dhcp_host_adapter::bind(lease);
  }
  void state_changed(dhcp::state from, dhcp::state to, io::ipv4_address address) noexcept {
    constexpr const char* names[] = {"init",  "selecting", "requesting", "probing",
                                     "bound", "renewing",  "rebinding",  "rebooting"};
    char text[16];
    changes.push_back(std::string(names[static_cast<int>(from)]) + ">" +
                      names[static_cast<int>(to)] + " " +
                      std::string(text, io::format(address, text)) + " " + std::to_string(binds));
  }
};
static_assert(dhcp::state_host<counting_host>);
static_assert(dhcp::wait_host<counting_host>);

// The server at 10.0.0.1 and a running client on a host without an address.
struct lease_world {
  explicit lease_world(lease_times times) {
    server.times = times;
    host.clock = &network.ex;
    network.ex.spawn(serve(server_host.net, server));
    network.ex.spawn(client.run(stop.token()));
  }
  lease_world(const lease_world&) = delete;
  lease_world& operator=(const lease_world&) = delete;
  ~lease_world() {
    stop.request_cancel();
    run(seconds(10)); // a check of an address ends before run() does
    server.stop.request_cancel();
    run(milliseconds(10));
  }
  void run(duration time) {
    (void)network.run_until([] { return false; }, time);
  }
  // Runs until the server has `count` requests; false if it takes longer than `limit`.
  bool requests(std::size_t count, duration limit) {
    return network.run_until([&] { return server.requests.size() >= count; }, limit);
  }
  // From the last request but one to the last: T1, when an ACK answered the first of them.
  [[nodiscard]] duration last_wait() const {
    return server.requests.back() - server.requests[server.requests.size() - 2];
  }
  [[nodiscard]] bool configured() const { return client_host.net.interface().configured(); }

  net::testing::sim_network network{7};
  net::testing::sim_host& server_host = network.add_host(1);
  net::testing::sim_host& client_host = network.add_host(2, false);
  timed_server server;
  fixed_buffer_pool<2048, 8> pool;
  net::legacy::udp_socket socket = *net::legacy::udp_bind(client_host.net, dhcp::client_port);
  counting_host host{client_host.net};
  io::cancel_source stop;
  dhcp::client<net::legacy::udp_socket, exec::executor, counting_host> client{
      socket, network.ex, host, client_host.net.mac(), pool, {.seed = random::key{0x6468, 0x6370}}};
};

// The wait before the client's first renewal, and before its second.
struct renewal_waits {
  duration first{}, second{};
};
renewal_waits waits_for(lease_times times) {
  lease_world world(times);
  renewal_waits waits;
  REQUIRE(world.requests(2, seconds(4000)));
  waits.first = world.last_wait();
  REQUIRE(world.requests(3, seconds(4000)));
  waits.second = world.last_wait();
  return waits;
}

// `wait` is half of the lease, within its fuzz of 1/32 and a little for the network.
bool is_default_t1(duration wait, std::uint32_t lease) {
  const duration half{seconds(lease).ns / 2};
  const duration fuzz{seconds(lease).ns / 32 + milliseconds(50).ns};
  return wait >= half - fuzz && wait <= half + fuzz;
}
} // namespace

TEST_CASE("dhcp: a T1 under the least renewal wait is not taken, so no server makes the client "
          "renew without a pause (RFC 2131 4.4.5)") {
  // The order of T1, T2 and the lease is right in each.
  for (const lease_times times :
       {lease_times{120, 0, 105}, lease_times{120, 1, 105}, lease_times{120, 1, 2},
        lease_times{3600, 59, 3150}, lease_times{20, 1, 17}}) {
    const renewal_waits waits = waits_for(times);
    CHECK(is_default_t1(waits.first, times.lease));
    CHECK(is_default_t1(waits.second, times.lease));
  }
}

TEST_CASE("dhcp: a T1 of the least renewal wait, or of half a short lease, is taken as sent") {
  const renewal_waits long_lease = waits_for({3600, 60, 3150});
  CHECK(long_lease.first >= seconds(60) - milliseconds(50));
  CHECK(long_lease.first <= seconds(60) + milliseconds(50));
  const renewal_waits short_lease = waits_for({40, 20, 35});
  CHECK(short_lease.first >= seconds(20) - milliseconds(50));
  CHECK(short_lease.first <= seconds(20) + milliseconds(50));
}

TEST_CASE("dhcp: a lease that runs out while its address is probed is not used, and the client "
          "starts over at the probe's pace") {
  lease_world world({.lease = 1, .t1 = {}, .t2 = {}});
  world.run(seconds(60));
  CHECK_EQ(world.host.binds, 0u);
  CHECK(world.client.stats().expirations >= 5u);
  // Three probes and the wait for late answers take at least 4 s.
  CHECK(world.server.discovers.size() <= 16u);
  CHECK(world.server.requests.size() <= 16u);
}

TEST_CASE("dhcp: a bound client given a lease of a few seconds renews at half of it and keeps "
          "its address") {
  lease_world world({.lease = 20, .t1 = {}, .t2 = {}});
  REQUIRE(world.requests(2, seconds(60)));
  world.server.times.lease = 2;
  REQUIRE(world.requests(3, seconds(60)));
  const std::size_t before = world.server.requests.size();
  bool kept = true;
  (void)world.network.run_until(
      [&] {
        kept &= world.configured();
        return !kept;
      },
      seconds(20));
  CHECK(kept);
  const std::size_t renewals = world.server.requests.size() - before;
  CHECK(renewals >= 17u);
  CHECK(renewals <= 22u);
}

TEST_CASE("dhcp: a host that follows the exchange is told each state change once, after its "
          "bind, with the address it is about") {
  lease_world world({.lease = 20, .t1 = {}, .t2 = {}});
  REQUIRE(world.requests(2, seconds(60))); // the REQUEST, then the first renewal
  world.run(seconds(1));                   // its ACK
  const std::vector<std::string> want = {
      "init>selecting 0.0.0.0 0",       "selecting>requesting 10.0.0.50 0",
      "requesting>probing 10.0.0.50 0", "probing>bound 10.0.0.50 1",
      "bound>renewing 10.0.0.50 1",     "renewing>bound 10.0.0.50 2"};
  CHECK_EQ(world.host.changes, want);
  CHECK(!dhcp::state_host<net::dhcp_host_adapter>); // a host without it: nothing called
}

TEST_CASE("dhcp: a renewal sent again is no state change: the host hears renewing and "
          "rebinding once each") {
  // A lease long enough that each state sends again: RFC 2131 4.4.5's wait is half the time
  // left, at least 60 s.
  lease_world world({.lease = 1000, .t1 = {}, .t2 = {}});
  REQUIRE(world.requests(1, seconds(60)));
  world.run(seconds(1)); // its ACK
  world.server.ignores_renewals = true;
  const std::size_t bound_at = world.server.requests.size();
  world.run(seconds(990)); // past T2 (875 s) to just before the lease ends
  // Renewals and rebinds were sent again, several in each state.
  REQUIRE(world.client.stats().renewals >= 2u);
  REQUIRE(world.client.stats().rebinds >= 2u);
  CHECK(world.server.requests.size() - bound_at >= 4u);
  std::size_t renewing = 0, rebinding = 0;
  for (const std::string& change : world.host.changes) {
    const std::size_t arrow = change.find('>');
    const std::size_t space = change.find(' ');
    CHECK(change.substr(0, arrow) != change.substr(arrow + 1, space - arrow - 1));
    renewing += change.starts_with("bound>renewing ") ? 1 : 0;
    rebinding += change.starts_with("renewing>rebinding ") ? 1 : 0;
  }
  CHECK_EQ(renewing, 1u);
  CHECK_EQ(rebinding, 1u);
}

TEST_CASE("dhcp: a host told what the client waits on gets the offer's, the conflict check's "
          "and the answer's waits, each ended by the next state") {
  lease_world world({.lease = 1000, .t1 = {}, .t2 = {}});
  REQUIRE(world.requests(1, seconds(60)));
  REQUIRE(world.network.run_until([&] { return world.configured(); }, seconds(30)));
  const std::vector<seen_wait>& waits = world.host.waits;
  // An offer (4 s, +/- 1 s), an answer to the REQUEST, three probes and the wait for late
  // answers to them, in that order, each ended by the state change after it but the probes'.
  CHECK_EQ(waits.size(), 6u);
  REQUIRE(waits.size() == 6u);
  CHECK(waits[0].what == dhcp::wait::on::offer);
  CHECK(waits[0].left >= seconds(3));
  CHECK(waits[0].left <= seconds(5));
  CHECK(waits[0].ended);
  CHECK(waits[1].what == dhcp::wait::on::answer);
  CHECK(waits[1].ended);
  for (std::size_t i = 2; i < 6; ++i) {
    CHECK(waits[i].what == dhcp::wait::on::check_timer);
    CHECK_EQ(waits[i].ended, i == 5);
  }
  CHECK(waits[2].left <= seconds(1)); // probe_wait
  CHECK(waits[3].left >= seconds(1)); // probe_min to probe_max
  CHECK(waits[3].left <= seconds(2));
  CHECK_EQ(waits[5].left, seconds(2)); // announce_wait
  // Each probe's wait begins when the one before it ends: its deadline is the timer's.
  for (std::size_t i = 3; i < 6; ++i)
    CHECK_EQ(waits[i].at, waits[i - 1].at + waits[i - 1].left);
}

TEST_CASE("dhcp: a renewal nobody answers is sent again at the deadline the client said it "
          "waits on") {
  lease_world world({.lease = 1000, .t1 = {}, .t2 = {}});
  REQUIRE(world.requests(1, seconds(60)));
  world.run(seconds(10)); // its ACK and the conflict check
  world.server.ignores_renewals = true;
  const std::size_t bound_at = world.server.requests.size();
  REQUIRE(world.requests(bound_at + 2, seconds(700)));
  // The first renewal's wait: the last told before the server had that renewal (it is told
  // as the renewal is sent), and when the second renewal came.
  const seen_wait* told = nullptr;
  for (const seen_wait& w : world.host.waits)
    if (w.at < world.server.requests[bound_at])
      told = &w;
  REQUIRE(told != nullptr);
  CHECK(told->what == dhcp::wait::on::answer);
  CHECK(told->at > world.server.requests[bound_at] - milliseconds(50));
  CHECK(told->left >= seconds(60)); // least_renewal_wait
  CHECK(!told->ended);              // a retransmission is no state change
  const instant again = world.server.requests[bound_at + 1];
  CHECK(again >= told->at + told->left);
  CHECK(again <= told->at + told->left + milliseconds(50));
}

TEST_CASE("dhcp: an ACK with a lease of zero is no lease: the client asks again with its "
          "back-off") {
  lease_world world({.lease = 0, .t1 = {}, .t2 = {}});
  world.run(seconds(200));
  CHECK(!world.configured());
  CHECK_EQ(world.client.stats().acks, 0u);
  // Four requests, 4 s to 32 s apart, for each DISCOVER.
  CHECK(world.server.discovers.size() >= 3u);
  CHECK(world.server.discovers.size() <= 5u);
  CHECK(world.server.requests.size() <= 4 * world.server.discovers.size());
}

TEST_CASE("dhcp: a renewal answered with a lease of zero leaves the lease that was granted, to "
          "its end") {
  lease_world world({.lease = 120, .t1 = {}, .t2 = {}});
  REQUIRE(world.requests(1, seconds(60)));
  world.server.times.lease = 0;
  const instant granted = world.server.requests.back();
  REQUIRE(world.network.run_until([&] { return world.configured(); }, seconds(60)));
  REQUIRE(world.network.run_until([&] { return !world.configured(); }, seconds(200)));
  const duration held = world.network.ex.now() - granted;
  CHECK(held >= seconds(119));
  CHECK(held <= seconds(121));
  CHECK_EQ(world.client.stats().expirations, 1u);
  CHECK(world.server.requests.size() <= 4u); // at T1 and T2, with the least wait between
}

namespace {
// A connection opened from the leased address, and how its read ended.
struct leased_connection {
  net::tcp_stream stream, peer;
  std::optional<io::error> error;
  instant ended{};
};

task<void> accept_one(net::tcp_listener& listener, leased_connection& out) {
  if (auto accepted = co_await listener.accept())
    out.peer = std::move(*accepted);
}

task<void> open_and_read(net::stack& st, leased_connection& out) {
  fixed_buffer_pool<2048, 1> pool;
  try {
    auto opened = co_await st.tcp_connect({addr(1), 80});
    REQUIRE(opened.has_value());
    out.stream = std::move(*opened);
    const auto got = co_await out.stream.read(pool.try_acquire());
    if (!got.status)
      out.error = got.status.error();
  } catch (const vtr::failure& f) {
    out.error = f.code();
  }
  out.ended = st.now();
}

// Opens a connection in the first lease, lets the server end that lease (`end`), and checks
// that the connection ends with it, before the client has the same address again.
void check_connection_ends(void (*end)(timed_server&)) {
  lease_world world({.lease = 120, .t1 = {}, .t2 = {}});
  auto listener = world.server_host.net.tcp_listen(80);
  leased_connection connection;
  REQUIRE(world.network.run_until([&] { return world.configured(); }, seconds(60)));
  world.network.ex.spawn(accept_one(listener, connection));
  world.network.ex.spawn(open_and_read(world.client_host.net, connection));
  REQUIRE(world.network.run_until([&] { return connection.peer.valid(); }, seconds(5)));
  end(world.server);
  REQUIRE(world.network.run_until([&] { return !world.configured(); }, seconds(200)));
  const instant lost = world.network.ex.now();
  world.server.naks_renewals = false;
  world.server.times.lease = 120;
  REQUIRE(world.network.run_until([&] { return world.configured(); }, seconds(60)));
  CHECK(connection.error == io::error::connection_aborted);
  CHECK(connection.ended <= lost + milliseconds(1));
  connection.stream = {};
  connection.peer = {};
}
} // namespace

TEST_CASE("dhcp: a lease ended by a NAK ends the connections from its address at once (RFC 2131 "
          "4.4.5)") {
  check_connection_ends([](timed_server& server) { server.naks_renewals = true; });
}

TEST_CASE("dhcp: a lease that expires ends the connections from its address at once (RFC 2131 "
          "4.4.5)") {
  check_connection_ends([](timed_server& server) { server.times.lease = 0; });
}
