// hello_web_events (tests/events_app.cpp) on the simulated web host: its event log seen end to end
// where hello.cpp does not reach it. An awaited route's answer and its throw, the fetcher's DNS
// answers, and the TLS handshakes, completed and failed; and on host events of their own, the mDNS
// address line fitted to the console and a console line's time as it was when logged, across the
// RTC's time and NTP's. Host 1 serves DNS (upstream.test is host 3), 2 the application, 3 the
// upstream (a 200 with a Date and no body), 4 is the client; one segment, fixed seeds.
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/log/sink.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/x509/certificate.hpp>

#include "../../web-app/test_credentials.hpp"
#include "logged.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

constexpr std::string_view upstream_date = "Mon, 14 Dec 2026 12:00:00 GMT";

// One upstream connection: the request read to its blank line, then a 200 with a Date
// field and no body; then the connection held until the client closes it.
task<void> upstream_connection(net::legacy::tcp_stream s, buffer_pool& pool,
                               io::cancel_token stop) {
  std::string seen;
  vtr::lease in = pool.try_acquire();
  while (seen.find("\r\n\r\n") == std::string::npos) {
    auto c = co_await s.read(std::move(in), stop);
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      co_return;
    seen.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
  }
  std::string text = "HTTP/1.1 200 OK\r\nDate: ";
  text.append(upstream_date).append("\r\nContent-Length: 0\r\n\r\n");
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await io::write_all(s, std::move(out), stop, io::write_option::flush);
  (void)co_await s.read(std::move(in), stop);
}

task<void> upstream(net::legacy::tcp_listener& listener, buffer_pool& pool, exec::executor& ex,
                    io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await listener.accept(stop);
    if (!s)
      co_return;
    ex.spawn(upstream_connection(std::move(*s), pool, stop));
  }
}

// What the client saw: the status code (0: no response), the body, and for HTTPS whether
// the handshake completed.
struct reply {
  int code = 0;
  std::string body;
  bool handshake = false;
};

// The response's status and body from its whole text.
void parse_reply(const std::string& text, reply* out) {
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 "))
    return;
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

// `path` as a request with Connection: close in a buffer of `pool`.
vtr::lease request_of(buffer_pool& pool, const std::string& path) {
  const std::string request =
      "GET " + path + " HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  return req;
}

// Reads `s` to its end into `text`.
template <class Stream>
task<void> read_all(Stream& s, buffer_pool& pool, std::string* text) {
  for (;;) {
    auto c = co_await s.read(pool.try_acquire(), {});
    if (!c.status || *c.status == 0)
      co_return;
    const auto b = c.buffer.bytes();
    text->append(reinterpret_cast<const char*>(b.data()), b.size());
  }
}

// GET `path` over plain HTTP on port 80.
task<void> get(net::stack& client, buffer_pool& pool, std::string path, reply* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  if (!(co_await io::write_all(*s, request_of(pool, path), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  co_await read_all(*s, pool, &text);
  parse_reply(text, out);
}

using provider = tls::default_provider;
using authenticator = tls::x509_authenticator<provider::schemes>;
using client_config = tls::client_config<provider, authenticator>;

// Wall time in the simulation: a fixed start plus the virtual time, inside the test
// certificates' validity.
struct virtual_wall_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return 1'796'083'200'000ull + static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};

// The client's TLS: a DRBG from a fixed seed, the wall clock, the test root, `name` asked.
// Mirrored in sim/twin_https.cpp (client_tls): change both.
struct client_tls {
  explicit client_tls(exec::executor& ex) : entropy(0x636c74), clock{&ex} {}
  random::seeded_source entropy;
  crypto::hmac_drbg drbg =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  virtual_wall_clock clock;
  x509::certificate anchors[1] = {
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)))};
  authenticator auth{anchors};
  client_config cfg{.random = drbg,
                    .clock = tls::clock_ref(clock),
                    .authenticator = auth,
                    .server_name = "vtr.local"};
  // One connection's TLS memory.
  std::array<std::byte, tls::max_record> in{};
  std::array<std::byte, 8192> out{};
  std::array<std::byte, 4096> plain{};
  std::array<std::byte, 8192> storage{}; // the server's Certificate, reassembled
};

// GET `path` over HTTPS on port 443: the handshake, the request, the response read to the
// server's close. Mirrored in sim/twin_https.cpp (get_secure): change both.
task<void> get_secure(net::stack& client, buffer_pool& pool, client_tls& tls_side, std::string path,
                      reply* out) {
  auto s = co_await net::legacy::tcp_connect(client, {addr(2), 443}, {});
  if (!s)
    co_return;
  using conn_type = tls::client<provider>;
  conn_type conn(tls_side.cfg, tls_side.storage);
  tls::stream_state<conn_type, net::tcp_stream> state(
      conn, std::move(*s),
      tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
  bool shaken = false;
  try {
    shaken = co_await state.handshake({});
  } catch (const vtr::failure&) {
    shaken = false;
  }
  out->handshake = shaken;
  if (shaken) {
    io::legacy_stream<decltype(state.handle())> hs(state.handle());
    if ((co_await hs.write(request_of(pool, path), {}, io::write_option::flush)).status) {
      std::string text;
      co_await read_all(hs, pool, &text);
      parse_reply(text, out);
    }
  }
  state.close();
  co_await state.quiesce();
}

struct twin {
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {})
      : env(random::key{seed, 2}), sim(seed, link) {
    for (std::uint8_t host = 1; host <= 4; ++host)
      sim.add_host(host);
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    script.hosts[0] = {"upstream.test", addr(3), 300};
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    listener.emplace(*net::legacy::tcp_listen(sim.hosts[2]->net, 80));
    sim.ex.spawn(upstream(*listener, upstream_pool, sim.ex, stop.token()));
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    // Every task (the servers, their connections, the DNS server, the upstream) ends
    // before the pools their leases come from.
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply request(std::string path) {
    reply out;
    REQUIRE(sim.run(get(sim.hosts[3]->net, client_pool, std::move(path), &out), seconds(120)));
    return out;
  }
  reply request_secure(std::string path) {
    reply out;
    REQUIRE(sim.run(get_secure(sim.hosts[3]->net, client_pool, *tls_side, std::move(path), &out),
                    seconds(120)));
    return out;
  }
  // What the event log recorded so far (the drain given a millisecond to run), each as
  // "LEVEL CATEGORY MESSAGE".
  std::vector<std::string> logged() {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    return hello_twin::logged_lines(env.log);
  }
  // The recorded lines that start with `prefix`.
  std::vector<std::string> lines(std::string_view prefix) {
    std::vector<std::string> out;
    for (std::string& line : logged())
      if (line.starts_with(prefix))
        out.push_back(std::move(line));
    return out;
  }

  // The pools and the environment (which owns the application's pools) before the
  // network: its stacks hold buffers until they are destroyed.
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<4096, 32> upstream_pool, client_pool;
  web::sim_host::environment env;
  net::testing::sim_network sim;
  std::optional<client_tls> tls_side{std::in_place, sim.ex};
  std::optional<net::udp_socket> dns_socket;
  std::optional<net::legacy::tcp_listener> listener;
  dns::testing::server_script script;
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web events twin: an awaited route's answer is logged once, with its status") {
  twin t;
  REQUIRE(t.started == 0);
  const auto got = t.request("/fetch");
  CHECK_EQ(got.code, 200);
  CHECK_EQ(got.body, upstream_date);
  const auto answered = t.lines("I http 10.0.0.4 GET /fetch ");
  REQUIRE(answered.size() == 1u);
  CHECK(answered[0].starts_with("I http 10.0.0.4 GET /fetch HTTP/1.1 200 "));
  CHECK(t.lines("E http ").empty()); // not also as a throw
}

TEST_CASE("hello-web events twin: an awaited route that throws is logged once, as an error") {
  twin t;
  CHECK_EQ(t.request("/fetch/fail").code, 500);
  const auto failed = t.lines("E http 10.0.0.4 GET /fetch/fail ");
  REQUIRE(failed.size() == 1u);
  CHECK(failed[0].starts_with("E http 10.0.0.4 GET /fetch/fail HTTP/1.1 threw: 500 "));
  CHECK(t.lines("I http 10.0.0.4 GET /fetch/fail ").empty());
  CHECK_EQ(t.request("/").code, 200); // and the next request as before
  CHECK_EQ(t.lines("I http 10.0.0.4 GET / ").size(), 1u);
}

TEST_CASE("hello-web events twin: an events route streams through the logged handler, and is "
          "logged when its stream ends") {
  twin t;
  const auto got = t.request("/ticks");
  CHECK_EQ(got.code, 200);
  // Each event one chunk (web::event_writer's send flushes it).
  const auto first = got.body.find("13\r\nevent:tick\ndata:1\n\n\r\n");
  const auto second = got.body.find("13\r\nevent:tick\ndata:2\n\n\r\n");
  const auto third = got.body.find("13\r\nevent:tick\ndata:3\n\n\r\n");
  REQUIRE(first != std::string::npos);
  CHECK(first < second);
  CHECK(second < third);
  CHECK(third != std::string::npos);
  std::vector<std::string> streamed;
  for (std::string& line : t.lines("I http "))
    if (line.find(" GET /ticks HTTP/1.1 200 ") != std::string::npos)
      streamed.push_back(std::move(line));
  CHECK_EQ(streamed.size(), 1u);
  CHECK(t.lines("E http ").empty()); // not also as a throw
}

TEST_CASE("hello-web events twin: the fetcher's lookup is logged with the address it found") {
  twin t;
  CHECK_EQ(t.request("/fetch").code, 200);
  const auto found = t.lines("I dns ");
  REQUIRE(found.size() == 1u);
  CHECK_EQ(found[0], "I dns upstream.test → 10.0.0.3"sv);
}

TEST_CASE("hello-web events twin: an HTTPS handshake is logged with its ALPN") {
  twin t;
  // Given credentials, the host made no self-signed identity: the client's chain is the test
  // root's, which a self-signed leaf would fail.
  CHECK(t.env.identity == nullptr);
  const auto secure = t.request_secure("/");
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  const auto shaken = t.lines("I tls ");
  REQUIRE(shaken.size() == 1u);
  CHECK_EQ(shaken[0], "I tls handshake, ALPN (none)"sv);
  CHECK_EQ(t.lines("I http 10.0.0.4 GET / HTTP/1.1 200 ").size(), 1u);
}

TEST_CASE("hello-web events twin: a handshake the client refuses is logged as a warning with "
          "its alert") {
  twin t;
  // The certificate is for vtr.local: the client refuses it with an alert.
  t.tls_side->cfg.server_name = "other.local";
  const auto refused = t.request_secure("/");
  CHECK(!refused.handshake);
  REQUIRE(t.sim.run_until([&] { return t.env.https->handshake_failures == 1; }, seconds(15)));
  const auto failed = t.lines("W tls ");
  REQUIRE(failed.size() == 1u);
  CHECK(failed[0].starts_with("W tls handshake failed: the client's alert "));
  CHECK(t.lines("I tls ").empty());
}

// --- the mDNS address line, on host_events of its own ---------------------------------------

namespace {
// An mdns::address_change's shape (host_events takes any): the lists now, gained and lost.
struct listed {
  io::ipv4_address v4{};
  std::span<const io::ipv6_address> v6{};
};
struct changed {
  listed now, added, lost;
};
struct still_clock {
  [[nodiscard]] instant now() const noexcept { return {}; }
};
// The line host_events writes for `change` to the hostname "vtr", as "LEVEL CATEGORY
// MESSAGE", checked to fit the console's 100 columns with the record's 20-column prefix.
std::string address_line_of(const changed& change) {
  using sinks_type = log::sinks<log::recording_sink<4>>;
  still_clock clock;
  web_host::host_events<web::event_log, sinks_type> events(clock_ref(clock),
                                                           sinks_type(log::recording_sink<4>{}));
  events.mdns_addresses(change, "vtr"sv);
  (void)events.logger().drain_some(4);
  const auto& recording = events.logger().sinks().get<0>();
  REQUIRE(recording.size() == 1u);
  const std::string line = hello_twin::logged_lines(&recording)[0];
  CHECK(line.size() - 7 + web_host::prefix_columns <= web_host::console_columns); // "I mdns "
  return line;
}
// 2001:db8:1111:2222:3333:4444:5555:666<last>, 38 columns.
io::ipv6_address long_v6(std::uint16_t last) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555,
                                       static_cast<std::uint16_t>(0x6660 + last));
}
} // namespace

TEST_CASE("hello-web events twin: an mDNS address line gives the change in full and the set as "
          "a count when four long IPv6 addresses do not fit the console") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(79), four};
  c.added = {{}, std::span(four).subspan(3)};
  CHECK_EQ(address_line_of(c), "I mdns vtr.local advertises 5 addresses "
                               "(2001:db8:1111:2222:3333:4444:5555:6664 added)");
  // All four gained at once: the change as a count too.
  c.now = {{}, four};
  c.added = {{}, four};
  CHECK_EQ(address_line_of(c), "I mdns vtr.local advertises 4 addresses (4 addresses added)");
}

TEST_CASE("hello-web events twin: an mDNS address line lists the addresses that fit, then "
          "\"and N more\"; a lost one is a warning") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(2), four};
  c.lost = {addr(1), {}};
  CHECK_EQ(address_line_of(c), "W mdns vtr.local advertises 10.0.0.2 and 4 more (10.0.0.1 lost)");
  // One long address beside: 48 columns, three more than the line has left.
  c.now = {addr(2), std::span(four).first(1)};
  CHECK_EQ(address_line_of(c), "W mdns vtr.local advertises 10.0.0.2 and 1 more (10.0.0.1 lost)");
  const std::array<io::ipv6_address, 2> two = {
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1),
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 2)};
  c.now = {addr(2), two};
  CHECK_EQ(address_line_of(c),
           "W mdns vtr.local advertises 10.0.0.2, 2001:db8::1, 2001:db8::2 (10.0.0.1 lost)");
  // At the edge: the set has 43 columns. Two addresses of 43 columns fit; of 44 they do not.
  std::array<io::ipv6_address, 1> one = {
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0x11, 0x2222, 0x3333, 0x4444, 0x5555, 1)};
  c.now = {addr(2), one};
  CHECK_EQ(address_line_of(c), "W mdns vtr.local advertises 10.0.0.2, "
                               "2001:db8:11:2222:3333:4444:5555:1 (10.0.0.1 lost)");
  one[0] = io::ipv6_address::from_groups(0x2001, 0xdb8, 0x111, 0x2222, 0x3333, 0x4444, 0x5555, 1);
  CHECK_EQ(address_line_of(c), "W mdns vtr.local advertises 10.0.0.2 and 1 more (10.0.0.1 lost)");
  // Two that fit (36 columns) but not with " and 1 more" after them.
  const std::array<io::ipv6_address, 2> middling = {
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0x1111, 0x2222, 0x3333, 0, 0, 1), long_v6(1)};
  c.now = {addr(2), middling};
  CHECK_EQ(address_line_of(c), "W mdns vtr.local advertises 10.0.0.2 and 2 more (10.0.0.1 lost)");
}

TEST_CASE("hello-web events twin: an mDNS address line names what was added and lost, and says "
          "when no address is left") {
  const std::array<io::ipv6_address, 1> link_local = {
      io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1)};
  changed c;
  c.now = {addr(2), link_local};
  c.added = {addr(2), {}};
  CHECK_EQ(address_line_of(c), "I mdns vtr.local advertises 10.0.0.2, fe80::1 (10.0.0.2 added)");
  c.lost = {addr(1), {}};
  CHECK_EQ(address_line_of(c),
           "W mdns vtr.local advertises 10.0.0.2, fe80::1 (10.0.0.2 added, 10.0.0.1 lost)");
  // At the edge: with both words and the comma, the set has 27 columns.
  std::array<io::ipv6_address, 1> beside = {
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 1, 2, 3, 4)};
  c.now = {addr(2), beside};
  CHECK_EQ(
      address_line_of(c),
      "W mdns vtr.local advertises 10.0.0.2, 2001:db8::1:2:3:4 (10.0.0.2 added, 10.0.0.1 lost)");
  beside[0] = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 1, 2, 3, 0x44);
  CHECK_EQ(address_line_of(c),
           "W mdns vtr.local advertises 10.0.0.2 and 1 more (10.0.0.2 added, 10.0.0.1 lost)");
  c = {};
  c.lost = {{}, link_local};
  CHECK_EQ(address_line_of(c), "W mdns vtr.local advertises no address (fe80::1 lost)");
}

// --- the lines' times and the status line's marks over the host's NTP events --------------

namespace {
// A clock the test sets.
struct set_clock {
  instant at{};
  [[nodiscard]] instant now() const noexcept { return at; }
};
// A console output that keeps what it is given.
struct kept_text {
  std::string* text;
  void write(std::string_view s) noexcept { text->append(s); }
};
} // namespace

TEST_CASE("hello-web events twin: a line logged with the RTC's time keeps its mark when NTP's "
          "time comes before the console prints it") {
  // The UEFI host's console, paced by its UART, prints a line seconds after it was logged;
  // NTP's time may come in between (hello_web_qemu's GET /now answered with the RTC's time).
  using console = log::console_sink<kept_text, true>;
  using sinks_type = log::sinks<console>;
  set_clock clock;
  std::string text;
  web_host::host_events<web::event_log, sinks_type, true> events(
      clock_ref(clock), sinks_type(console(kept_text{&text}, {.colors = false})));
  constexpr std::int64_t noon_ns = 1'797'249'600'000'000'000; // 2026-12-15T12:00:00Z
  clock.at = instant{} + milliseconds(500);
  events.address(addr(4), addr(1)); // before any wall clock: the uptime
  clock.at = instant{} + seconds(1);
  events.ntp_rtc_time(noon_ns);
  (void)events.logger().drain_some(1); // a sink keeps one change back (log::line_clock)
  clock.at = instant{} + seconds(2);
  events.address(addr(2), addr(1));
  clock.at = instant{} + seconds(3);
  events.ntp_wall_time(noon_ns + 2'000'000'000 + 500'000'000); // the RTC was 0.5 s slow
  clock.at = instant{} + seconds(4);
  events.address(addr(3), addr(1));
  (void)events.logger().drain_some(4);
  CHECK_EQ(text, std::string("+0.500 I dhcp address 10.0.0.4, DNS server 10.0.0.1\n"
                             "~12:00:01.00 I dhcp address 10.0.0.2, DNS server 10.0.0.1\n"
                             "12:00:03.500 I dhcp address 10.0.0.3, DNS server 10.0.0.1\n"));
}

TEST_CASE("hello-web events twin: the status line's kiss stays while not synchronized, then for "
          "status_kiss_shown after it came, timed from when it came") {
  using sinks_type = log::sinks<log::recording_sink<8>>;
  set_clock clock{.at = instant{} + seconds(1000)};
  web_host::host_events<web::event_log, sinks_type, true> events(
      clock_ref(clock), sinks_type(log::recording_sink<8>{}));
  const io::ipv6_endpoint server(io::ipv4_endpoint(addr(10), 123));
  const auto kiss = [&](std::uint32_t code) {
    events.ntp_association(
        {.what = ntp::association_event::kind::kiss, .association = 0, .kiss_code = code}, server);
  };
  const auto shown = [&] { return events.ntp_marks_at(clock.at, seconds(86'400)).kiss_code; };
  kiss(ntp::deny_code);
  CHECK_EQ(shown(), ntp::deny_code);
  CHECK(events.ntp_marks_at(clock.at, seconds(86'400)).kiss_from ==
        io::ipv6_address::mapped(addr(10)));
  // Not synchronized: however old, it stays.
  clock.at = clock.at + web_host::status_kiss_shown * 6;
  CHECK_EQ(shown(), ntp::deny_code);
  // Synchronized: an old kiss is gone; a new one stays for status_kiss_shown from its
  // arrival (not from the clock's origin), then goes.
  events.ntp_adjusted({.what = ntp::adjustment::kind::slewed}, 0.001, 2);
  CHECK_EQ(shown(), 0u);
  kiss(ntp::rate_code);
  const instant came = clock.at;
  clock.at = came + web_host::status_kiss_shown - seconds(1);
  CHECK_EQ(shown(), ntp::rate_code);
  clock.at = came + web_host::status_kiss_shown;
  CHECK_EQ(shown(), 0u);
  (void)events.logger().drain_some(8);
}

// --- the live log (web::live_log at /log, a ring of 8 lines) ------------------------------

namespace {

// Connects to port 80 and asks for /log; the stream into `out` (none when either fails).
task<void> open_log(net::stack& client, buffer_pool& pool,
                    std::optional<net::legacy::tcp_stream>* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  if ((co_await io::write_all(*s, request_of(pool, "/log"), {}, io::write_option::flush)).status)
    out->emplace(std::move(*s));
}

// Reads `s` into `text` until it holds `marker` (`found` set) or the stream ends.
task<void> read_until(net::legacy::tcp_stream& s, buffer_pool& pool, std::string* text,
                      std::string marker, bool* found) {
  while (text->find(marker) == std::string::npos) {
    auto c = co_await s.read(pool.try_acquire(), {});
    if (!c.status || *c.status == 0)
      co_return;
    const auto b = c.buffer.bytes();
    text->append(reinterpret_cast<const char*>(b.data()), b.size());
  }
  *found = true;
}

} // namespace

TEST_CASE("hello-web events twin: the live log streams each record in order, as the console "
          "colours it, named by its level") {
  twin t;
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(t.sim.run(open_log(t.sim.hosts[3]->net, t.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  CHECK_EQ(t.request("/a").code, 404);
  CHECK_EQ(t.request("/b").code, 404);
  CHECK_EQ(t.request("/c").code, 404);
  std::string text;
  bool found = false;
  REQUIRE(t.sim.run(read_until(*log, t.client_pool, &text, "GET /c ", &found), seconds(10)));
  REQUIRE(found);
  const auto a = text.find("GET /a ");
  const auto b = text.find("GET /b ");
  const auto c = text.find("GET /c ");
  REQUIRE(a != std::string::npos);
  CHECK(a < b);
  CHECK(b < c);
  // Each a notice (404), its line the console's: the level's letter and the category in
  // their colours.
  const auto line = text.rfind("event:notice\ndata:", c);
  REQUIRE(line != std::string::npos);
  CHECK(text.find("\x1b[96mN\x1b[0m", line) < c);
  CHECK_EQ(t.env.live_log->streams(), 1u);
  CHECK_EQ(t.env.live_log->dropped(), 0u);
}

namespace {

// A stream's response as a client that stops reading sees it: writes collect into `text`;
// a flush while `stalled` waits until release() (the client reads again) or the stop.
struct stalled_out {
  explicit stalled_out(exec::executor& ex) : resumed(ex) {}
  vtr::task<bool> write(std::string_view piece) {
    text.append(piece);
    co_return true;
  }
  vtr::task<bool> flush() {
    ++flushes;
    if (stalled)
      (void)co_await resumed.wait(stop_source.token());
    co_return !stop_source.token().requested();
  }
  [[nodiscard]] io::cancel_token stop() const noexcept {
    return const_cast<io::cancel_source&>(stop_source).token();
  }
  void release() noexcept {
    stalled = false;
    resumed.set();
  }
  std::string text;
  bool stalled = true;
  unsigned flushes = 0;
  sync::event resumed;
  io::cancel_source stop_source;
};

// Logs line `n` into `feed` as the sink does: begin, the text, commit.
void log_line(web::log_feed& feed, unsigned n) {
  feed.begin();
  const std::string text = "line " + std::to_string(n) + "\n";
  feed.write(text);
  feed.commit(log::level::info);
}

// log_stream over `out` and `view`, as the router runs it.
task<void> stream_to(stalled_out& out, web::host_view& view) {
  web::event_writer writer(out);
  co_await web::log_stream(writer, view);
}

} // namespace

TEST_CASE("hello-web events twin: a stalled live-log reader gets dropped N while the logger "
          "keeps logging") {
  twin t;
  web::log_feed feed(t.sim.ex, 4);
  web::host_view view;
  view.show_live_log(feed);
  stalled_out out(t.sim.ex);
  log_line(feed, 0);
  t.sim.ex.spawn(stream_to(out, view));
  // The stream sends line 0 and stalls in its flush; meanwhile the logger writes 20 more.
  (void)t.sim.run_until([&] { return out.flushes == 1; }, seconds(1));
  REQUIRE(out.flushes == 1u);
  for (unsigned n = 1; n <= 20; ++n)
    log_line(feed, n); // never waits: the ring takes each over the oldest
  CHECK_EQ(feed.next(), 21u);
  out.release();
  (void)t.sim.run_until([&] { return out.text.find("data:line 20\n") != std::string::npos; },
                        seconds(1));
  // Line 0, then the 16 lines the ring lost as one event, then the four it holds, in order.
  CHECK_EQ(out.text, "event:info\ndata:line 0\n\n"
                     "event:dropped\ndata:16\n\n"
                     "event:info\ndata:line 17\n\nevent:info\ndata:line 18\n\n"
                     "event:info\ndata:line 19\n\nevent:info\ndata:line 20\n\n");
  CHECK_EQ(feed.dropped(), 16u);
  CHECK_EQ(out.flushes, 2u); // the dropped event and four lines in one flush
  CHECK_EQ(feed.streams(), 1u);
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
  CHECK_EQ(feed.streams(), 0u);
}

TEST_CASE("hello-web events twin: a live-log stream whose client goes frees its slot") {
  twin t;
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(t.sim.run(open_log(t.sim.hosts[3]->net, t.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  CHECK_EQ(t.request("/a").code, 404); // a line to read
  std::string text;
  bool found = false;
  REQUIRE(t.sim.run(read_until(*log, t.client_pool, &text, "GET /a ", &found), seconds(10)));
  REQUIRE(found);
  CHECK_EQ(t.env.live_log->streams(), 1u);
  log.reset(); // the client goes while the stream waits for a line
  (void)t.sim.run_until([&] { return t.env.live_log->streams() == 0; }, seconds(10));
  CHECK_EQ(t.env.live_log->streams(), 0u);
  // The stream's request is logged once it ends.
  CHECK_EQ(t.lines("I http :: GET /log HTTP/1.1 200 ").size(), 1u);
}
