// DNS, NTP and DHCP over Windows' completion port on loopback: their libraries as they are,
// on iocp's sockets through io::legacy, as they run on io_uring's.
//
// Half the cases give a receive loop a flood of connection_refused: on a socket that asked
// for it, Windows reports a port unreachable for a datagram sent earlier as the end of the
// next receive. A loop must neither turn without waiting nor end. The sockets count both,
// so a case proves that its flood arrived.
#include "fixtures.hpp"

#include <array>
#include <optional>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/ntp.hpp>

using namespace vtr;
using namespace vtr::windows_tests;
using io::ipv4_endpoint;

// --- DNS -----------------------------------------------------------------------------------

namespace {
struct socket_source {
  using socket_type = socket;
  host* on;
  tally* seen;
  refusals unreachable = refusals::dropped;
  io::result<socket> open() { return socket(on->events, *seen, unreachable); }
};
using streams = io::legacy_stream_source<iocp::tcp_stream_source>;
using tcp_listener = io::legacy_listener<iocp::tcp_listener>;

dns::testing::server_script one_name() {
  dns::testing::server_script script;
  script.hosts[0] = {.name = "host.test", .address = io::ipv4_address::from_octets(192, 0, 2, 7)};
  return script;
}

template <class R>
task<void> look_up(R& resolver, const char* name, dns::result* out) {
  *out = co_await resolver.resolve(name, dns::type_a);
}

task<void> wait_until(host& h, time::instant at) {
  co_await io::pause_until(h.ex, at, h.stop.token());
}

// One query over TCP, answered from `script` (RFC 7766: a length before each message).
task<void> answer_over_tcp(tcp_listener& listener, buffer_pool& pool,
                           const dns::testing::server_script& script) {
  auto stream = co_await listener.accept();
  if (!stream)
    co_return;
  lease in = pool.try_acquire();
  while (in.size() < 2 || in.size() < 2u + load_be16(in.bytes().data())) {
    auto got = co_await stream->read(std::move(in));
    in = std::move(got.buffer);
    if (!got.status || *got.status == 0)
      co_return;
  }
  dns::reader r(in.bytes().subspan(2));
  const auto head = r.read_header();
  dns::reader::question q;
  if (!head || !r.read_question(q))
    co_return;
  lease out = pool.try_acquire();
  const std::size_t n = dns::testing::build_reply(script, head->id, q, out.spare().subspan(2));
  store_be16(out.spare().data(), static_cast<std::uint16_t>(n));
  out.commit(static_cast<std::uint32_t>(n + 2));
  (void)co_await io::write_all(*stream, std::move(out));
}
} // namespace

TEST_CASE("layers: a DNS name and a missing one resolve over iocp") {
  host h;
  tally asked, answering;
  socket server(h.events, answering);
  auto script = one_name();
  h.ex.spawn(dns::testing::serve(server, h.pool, script, h.stop.token()));
  socket_source sockets{&h, &asked};
  dns::resolver<socket_source, exec::executor> resolver(sockets, h.ex, h.pool, {.seed = key});
  const std::array servers{server.local_endpoint()};
  resolver.set_servers(servers);
  dns::result found, missing;
  h.run(look_up(resolver, "host.test", &found));
  h.run(look_up(resolver, "other.test", &missing));
  h.finish();
  CHECK(found.code == dns::status::ok);
  CHECK_EQ(found.count, 1);
  CHECK(found.v4(0) == script.hosts[0].address);
  CHECK(missing.code == dns::status::no_such_name);
  CHECK_EQ(script.queries, 2u);
}

TEST_CASE("layers: a truncated DNS answer is asked for again over iocp's TCP") {
  host h;
  tally asked, answering;
  // One port number that is free in both protocols: Windows reserves ranges in each.
  std::optional<socket> udp;
  io::result<tcp_listener> listener = std::unexpected(io::error::address_in_use);
  for (int i = 0; i < 50 && !listener; ++i) {
    udp.emplace(h.events, answering);
    listener = io::legacy_open(
        [&] { return iocp::tcp_listener::listen(h.events, udp->local_endpoint()); });
  }
  REQUIRE(listener.has_value());
  socket& server = *udp;
  auto truncated = one_name();
  truncated.mode = dns::testing::server_script::reply::truncated;
  const auto full = one_name();
  h.ex.spawn(dns::testing::serve(server, h.pool, truncated, h.stop.token()));
  h.ex.spawn(answer_over_tcp(*listener, h.pool, full));
  socket_source sockets{&h, &asked};
  streams connections(iocp::tcp_stream_source{&h.events});
  dns::resolver<socket_source, exec::executor, 8, alloc::default_pool, streams> resolver(
      sockets, connections, h.ex, h.pool, {.seed = key});
  const std::array servers{server.local_endpoint()};
  resolver.set_servers(servers);
  dns::result found;
  h.run(look_up(resolver, "host.test", &found));
  h.finish();
  CHECK(found.code == dns::status::ok);
  CHECK(found.v4(0) == full.hosts[0].address);
  CHECK_EQ(resolver.tcp_stats().queries, 1u);
}

TEST_CASE("layers: a DNS server whose port refuses costs a lookup its timeouts, no spin") {
  host h;
  tally asked;
  socket_source sockets{&h, &asked, refusals::reported};
  dns::resolver<socket_source, exec::executor> resolver(
      sockets, h.ex, h.pool, {.seed = key, .timeout = time::milliseconds(50), .attempts = 2});
  const std::array servers{h.unused()};
  resolver.set_servers(servers);
  dns::result none, found;
  const auto start = h.ex.now();
  h.run(look_up(resolver, "host.test", &none));
  CHECK(h.ex.now() - start >= time::milliseconds(150)); // 50 ms, then 100
  CHECK(none.code == dns::status::timed_out);
  CHECK_EQ(asked.receives, 2);
  CHECK_EQ(asked.refused, 2);
  // The server comes back. The failure is remembered (RFC 9520 3.2): a lookup at once gets it
  // again and asks nobody; one after `expires` finds the name.
  tally answering;
  socket server(h.events, answering, refusals::dropped, servers[0].port());
  auto script = one_name();
  h.ex.spawn(dns::testing::serve(server, h.pool, script, h.stop.token()));
  dns::result again;
  h.run(look_up(resolver, "host.test", &again));
  CHECK(again.code == dns::status::timed_out);
  CHECK(again.from_cache);
  CHECK_EQ(asked.receives, 2);
  h.run(wait_until(h, none.expires));
  h.run(look_up(resolver, "host.test", &found));
  h.finish();
  CHECK(found.code == dns::status::ok);
}

// --- NTP -----------------------------------------------------------------------------------

namespace {
const ntp::leap_table leaps = ntp::leap_table::builtin();
// The executor's clock counted from a day in 2026, `ahead` of it.
struct tai_clock {
  exec::executor* ex;
  ntp::duration ahead{};
  ntp::instant tai_now() {
    const timebase::utc_time day{timebase::days_from_civil(2026, 12, 9) * 86400, 0, false};
    return *leaps.to_tai(day) + ahead + ntp::duration::nanoseconds(ex->now().ns);
  }
  [[nodiscard]] ntp::server_status status() const { return {.synchronized = true}; }
};
constexpr std::int64_t tenth_of_a_second = 100'000'000; // ns

// A server two seconds ahead, with a socket of its own.
struct ntp_service {
  ntp_service(host& h, refusals r)
      : clock{&h.ex, ntp::duration::seconds(2)}, sock(h.events, seen, r),
        server(sock, h.ex, clock, leaps, h.pool, cfg, stats) {}
  tally seen;
  tai_clock clock;
  socket sock;
  ntp::server_config cfg{.seed = key};
  ntp::server_stats stats;
  ntp::server<socket, exec::executor, tai_clock> server;
};

using measurement = std::expected<ntp::sample, ntp::query_error>;
struct ntp_asker {
  ntp_asker(host& h, const ntp::client_config& config, refusals r = refusals::dropped)
      : clock{&h.ex}, sock(h.events, seen, r), cfg(config),
        client(sock, h.ex, clock, leaps, h.pool, cfg, stats) {}
  tally seen;
  tai_clock clock;
  socket sock;
  ntp::client_config cfg;
  ntp::client_stats stats;
  ntp::client<socket, exec::executor, tai_clock> client;
};
task<void> query(ntp_asker& asker, ipv4_endpoint server, std::optional<measurement>* out) {
  out->emplace(co_await asker.client.query(server));
}
bool two_seconds_ahead(const std::optional<measurement>& got) {
  if (!got || !got->has_value())
    return false;
  const auto error = ((*got)->offset - ntp::duration::seconds(2)).ns_nearest();
  return error > -tenth_of_a_second && error < tenth_of_a_second;
}
} // namespace

TEST_CASE("layers: an NTP query over iocp finds a server's clock two seconds ahead") {
  host h;
  ntp_service service(h, refusals::dropped);
  h.ex.spawn(service.server.run(h.stop.token()));
  ntp_asker asker(h, {.seed = key});
  std::optional<measurement> got;
  h.run(query(asker, service.sock.local_endpoint(), &got));
  h.finish();
  CHECK(two_seconds_ahead(got));
}

TEST_CASE("layers: a flood of refusals never holds up an NTP server that did not ask") {
  // Waiting after each of twelve refusals, 1 ms doubling to a second, takes three seconds.
  host h;
  ntp_service service(h, refusals::dropped);
  h.run(provoke(h, service.sock, 12));
  h.ex.spawn(service.server.run(h.stop.token()));
  ntp_asker asker(h, {.seed = key, .timeout = time::milliseconds(500), .attempts = 1});
  std::optional<measurement> got;
  h.run(query(asker, service.sock.local_endpoint(), &got));
  h.finish();
  CHECK(two_seconds_ahead(got));
  CHECK_EQ(service.seen.refused, 0);
}

TEST_CASE("layers: an NTP server that has refusals reported waits after each, and answers") {
  host h;
  ntp_service service(h, refusals::reported);
  h.run(provoke(h, service.sock, 6));
  const auto start = h.ex.now();
  h.ex.spawn(service.server.run(h.stop.token()));
  ntp_asker asker(h, {.seed = key, .timeout = time::seconds(20), .attempts = 1});
  std::optional<measurement> got;
  h.run(query(asker, service.sock.local_endpoint(), &got));
  const auto took = h.ex.now() - start;
  h.finish();
  CHECK(two_seconds_ahead(got));
  CHECK_EQ(service.seen.refused, 6);
  CHECK_EQ(service.stats.socket_errors, 6u);
  CHECK(service.seen.receives <= 8);     // the refusals, the request, the wait for the next
  CHECK(took >= time::milliseconds(63)); // 1 + 2 + 4 + 8 + 16 + 32
}

TEST_CASE("layers: refusals cost an NTP client one attempt each, and it goes on") {
  host h;
  ntp_service service(h, refusals::dropped);
  h.ex.spawn(service.server.run(h.stop.token()));
  ntp_asker asker(h, {.seed = key, .timeout = time::milliseconds(50), .attempts = 3},
                  refusals::reported);
  h.run(provoke(h, asker.sock, 4));
  std::optional<measurement> first, second;
  const auto start = h.ex.now();
  h.run(query(asker, service.sock.local_endpoint(), &first));
  CHECK(h.ex.now() - start >= time::milliseconds(150)); // each attempt is waited out
  CHECK_EQ(asker.seen.refused, 3);
  CHECK_EQ(asker.seen.receives, 3);
  h.run(query(asker, service.sock.local_endpoint(), &second));
  h.finish();
  REQUIRE(first.has_value());
  CHECK(!first->has_value());
  CHECK(two_seconds_ahead(second));
  CHECK_EQ(asker.seen.refused, 4);
}

namespace {
struct adjustments {
  io::cancel_source stop;
  int count = 0;
};
template <class C>
task<void> discipline(C& client, adjustments& seen) {
  (void)co_await client.run(
      +[](void* p, const ntp::adjustment&) noexcept {
        auto& a = *static_cast<adjustments*>(p);
        ++a.count;
        a.stop.request_cancel();
      },
      &seen, seen.stop.token());
}
} // namespace

TEST_CASE("layers: the full NTP client outlives refusals and disciplines its clock") {
  host h;
  ntp_service service(h, refusals::dropped);
  h.ex.spawn(service.server.run(h.stop.token()));
  tally seen;
  socket sock(h.events, seen, refusals::reported);
  tai_clock clock{&h.ex};
  ntp::full_client_stats stats;
  const ntp::engine_config cfg{.seed = key, .min_poll = 0, .max_poll = 0, .burst_interval = 0.05};
  ntp::full_client<socket, exec::executor, tai_clock> client(sock, h.ex, clock, leaps, h.pool, cfg,
                                                             stats);
  REQUIRE(client.add_server(service.sock.local_endpoint()).has_value());
  h.run(provoke(h, sock, 3));
  adjustments made;
  typename exec::executor::deadline limit(h.ex, made.stop, h.ex.now() + time::seconds(20));
  h.run(discipline(client, made));
  h.finish();
  CHECK_EQ(made.count, 1);
  CHECK_EQ(seen.refused, 3);
  CHECK_EQ(stats.socket_errors, 3u);
  CHECK(static_cast<std::uint64_t>(seen.receives) <= stats.sent * 2 + 3);
}

// --- DHCP ----------------------------------------------------------------------------------

namespace {
// The client's broadcasts go to a port on loopback instead: nothing leaves the machine.
class to_loopback : public socket {
public:
  to_loopback(host& h, tally& seen, ipv4_endpoint server)
      : socket(h.events, seen, refusals::reported), server_(server) {}
  auto send_to(lease buffer, ipv4_endpoint, io::cancel_token token = {}) {
    return socket::send_to(std::move(buffer), server_, token);
  }

private:
  ipv4_endpoint server_;
};
struct no_interface {
  void bind(const dhcp::lease_info&) {}
  void unbind() {}
  void probe(io::ipv4_address) {}
  bool conflict() { return false; }
  void probe_done() {}
};
} // namespace

TEST_CASE("layers: a DHCP client whose requests are all refused keeps its pace") {
  host h;
  tally seen;
  to_loopback sock(h, seen, h.unused());
  no_interface interface;
  // A DISCOVER every 0.1 to 2.1 s: the client varies the interval by up to a second.
  const dhcp::config cfg{.seed = key,
                         .initial_retransmit = time::milliseconds(1100),
                         .max_retransmit = time::milliseconds(1100)};
  dhcp::client<to_loopback, exec::executor, no_interface> client(sock, h.ex, interface, {}, h.pool,
                                                                 cfg);
  io::cancel_source stop;
  typename exec::executor::deadline limit(h.ex, stop, h.ex.now() + time::seconds(4));
  h.run(client.run(stop.token())); // until the deadline: the refusals do not end it
  h.finish();
  CHECK(seen.refused >= 1);
  CHECK(client.stats().discovers >= 2);
  CHECK(client.stats().discovers <= 41);
  CHECK_EQ(client.stats().receive_errors, static_cast<std::uint64_t>(seen.refused));
  CHECK(static_cast<std::uint64_t>(seen.receives) <= client.stats().discovers + 1);
}
