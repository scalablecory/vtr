// hello_web_events (tests/events_app.cpp) on the simulated web host: its event log seen end to end
// where hello.cpp does not reach it. An awaited route's answer and its throw, the fetcher's DNS
// answers, and the TLS handshakes, completed and failed; and on host events of their own, the mDNS
// address lines (every address, whole or not at all) and a console line's time as it was when
// logged, across the RTC's time and NTP's. Host 1 serves DNS (upstream.test is host 3), 2 the
// application, 3 the upstream (a 200 with a Date and no body), 4 is the client; one segment, fixed
// seeds.
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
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
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/x509/certificate.hpp>

#include "../../web-app/test_credentials.hpp"
#include "logged.hpp"
#include "tls_client.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

constexpr std::string_view upstream_date = "Mon, 14 Dec 2026 12:00:00 GMT";

std::string_view plain_selection() { return "plain"; }
std::string_view fetch_selection(web::fetcher&) { return "fetch"; }

// One upstream connection: the request read to its blank line, then a 200 with a Date
// field and no body; then the connection held until the client closes it. Mirrored over
// IPv6 in events6_twin_test.cpp: change both.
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
    in.clear();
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

using hello_tls::get;
using hello_tls::get_secure;
using hello_tls::read_all;
using hello_tls::reply;
using hello_tls::request_of;
using authenticator = tls::x509_authenticator<hello_tls::provider::schemes>;

// Wall time in the simulation: a fixed start plus the virtual time, inside the test
// certificates' validity.
struct virtual_wall_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return 1'796'083'200'000ull + static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};

// The test root, the client's one trust anchor: parsed once, alive to the program's end.
std::span<const x509::certificate> test_root() {
  static const x509::certificate anchors[1] = {
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)))};
  return anchors;
}

// The client's TLS (tls_client.hpp): the test root, the wall clock.
using client_tls = hello_tls::client_tls<authenticator, virtual_wall_clock>;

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
    REQUIRE(sim.run(get_secure(sim.hosts[3]->net, client_pool, *tls_side,
                               io::ipv4_endpoint{addr(2), 443}, std::move(path), &out),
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
  std::optional<client_tls> tls_side{std::in_place, sim.ex, authenticator{test_root()}};
  std::optional<net::udp_socket> dns_socket;
  std::optional<net::legacy::tcp_listener> listener;
  dns::testing::server_script script;
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web events twin: the application names a fetcher only when a route binds it") {
  using bare_api = web::routes<web::get<"/", plain_selection>>;
  using selected_api = web::routes<web::get<"/", fetch_selection>>;
  using bare = web_host::application<bare_api, web::fetcher, web_host::no_clock, web_host::no_view>;
  using selected =
      web_host::application<selected_api, web::fetcher, web_host::no_clock, web_host::no_view>;
  CHECK((std::is_same_v<typename bare::fetcher_type, web_host::no_fetcher>));
  CHECK(!bare::fetches);
  CHECK((std::is_same_v<typename selected::fetcher_type, web::fetcher>));
  CHECK(selected::fetches);
}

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

TEST_CASE("hello-web events twin: the fetcher's resolver follows the lease's DNS server") {
  twin t;
  REQUIRE(t.started == 0);
  t.env.dns_server = {}; // the lease given up: no DNS server
  t.env.address_changed();
  CHECK_EQ(t.request("/fetch").code, 502);
  t.env.dns_server = addr(1); // bound again
  t.env.address_changed();
  CHECK_EQ(t.request("/fetch").code, 200);
  CHECK_EQ(t.lines("I dns upstream.test → 10.0.0.3").size(), 1u);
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
using address_sinks = log::sinks<log::recording_sink<80>>;
using address_events = web_host::host_events<web::event_log, address_sinks>;
// The lines host_events writes for `change` to `hostname`, each as "LEVEL CATEGORY MESSAGE",
// joined by newlines; `before` records logged first (link lines), which the result leaves
// out.
std::string address_lines_of(const changed& change, std::string_view hostname = "vtr"sv,
                             std::size_t before = 0) {
  still_clock clock;
  address_events events(clock_ref(clock), address_sinks(log::recording_sink<80>{}));
  for (std::size_t i = 0; i < before; ++i)
    events.link(true);
  events.mdns_addresses(change, hostname);
  (void)events.logger().drain_some(80);
  const auto& recording = events.logger().sinks().get<0>();
  std::string out;
  const std::vector<std::string> lines = hello_twin::logged_lines(&recording);
  for (std::size_t i = before; i < lines.size(); ++i)
    out += lines[i] + "\n";
  return out;
}
// 2001:db8:1111:2222:3333:4444:5555:666<last>, 38 columns.
io::ipv6_address long_v6(std::uint16_t last) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555,
                                       static_cast<std::uint16_t>(0x6660 + last));
}
// long_v6(last)'s text.
std::string long_text(std::uint16_t last) {
  return "2001:db8:1111:2222:3333:4444:5555:666" + std::to_string(last);
}
// The lines in `lines` that name `address` as a whole field: followed by " (", or ending.
std::size_t naming(const std::string& lines, const std::string& address) {
  std::size_t count = 0;
  for (std::size_t at = lines.find(address); at != std::string::npos;
       at = lines.find(address, at + 1)) {
    const std::string_view after = std::string_view(lines).substr(at + address.size());
    count += after.starts_with(" (") || after.starts_with("\n") ? 1 : 0;
  }
  return count;
}
} // namespace

TEST_CASE("hello-web events twin: after a gain the mDNS address lines name every address "
          "advertised, four long IPv6 ones included, each gained one marked") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(79), four};
  c.added = {{}, std::span(four).subspan(3)};
  std::string lines = address_lines_of(c);
  CHECK_EQ(lines, "I mdns vtr.local advertises 10.0.0.79 (1 of 5)\n"
                  "I mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(3) +
                      " (4 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(4) + " (5 of 5, added)\n");
  for (std::uint16_t k = 1; k <= 4; ++k)
    CHECK_EQ(naming(lines, long_text(k)), 1u);
  // All four gained at once: each named, each marked.
  c.now = {{}, four};
  c.added = {{}, four};
  lines = address_lines_of(c);
  std::string expected;
  for (std::uint16_t k = 1; k <= 4; ++k) {
    CHECK_EQ(naming(lines, long_text(k)), 1u);
    expected += "I mdns vtr.local advertises " + long_text(k) + " (" + std::to_string(k) +
                " of 4, added)\n";
  }
  CHECK_EQ(lines, expected);
}

TEST_CASE("hello-web events twin: after a loss the mDNS address lines are warnings naming every "
          "address still advertised and each one lost, four long IPv6 ones included") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(2), std::span(four).first(2)};
  c.lost = {{}, std::span(four).subspan(2)};
  std::string lines = address_lines_of(c);
  CHECK_EQ(lines, "W mdns vtr.local advertises 10.0.0.2 (1 of 3)\n"
                  "W mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 3)\n"
                      "W mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 3)\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(3) +
                      "\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(4) + "\n");
  for (std::uint16_t k = 1; k <= 4; ++k)
    CHECK_EQ(naming(lines, long_text(k)), 1u);
  // The IPv4 address lost with all four IPv6 ones kept.
  c.now = {{}, four};
  c.lost = {addr(1), {}};
  lines = address_lines_of(c);
  CHECK_EQ(lines, "W mdns vtr.local advertises " + long_text(1) +
                      " (1 of 4)\n"
                      "W mdns vtr.local advertises " +
                      long_text(2) +
                      " (2 of 4)\n"
                      "W mdns vtr.local advertises " +
                      long_text(3) +
                      " (3 of 4)\n"
                      "W mdns vtr.local advertises " +
                      long_text(4) +
                      " (4 of 4)\n"
                      "W mdns vtr.local no longer advertises 10.0.0.1\n");
}

TEST_CASE("hello-web events twin: after a mixed change the mDNS address lines name every "
          "address advertised, those gained marked, and every address lost") {
  const std::array<io::ipv6_address, 4> now = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  const std::array<io::ipv6_address, 2> gone = {long_v6(5), long_v6(6)};
  changed c;
  c.now = {addr(2), now};
  c.added = {addr(2), std::span(now).subspan(2)};
  c.lost = {addr(1), gone};
  const std::string lines = address_lines_of(c);
  CHECK_EQ(lines, "W mdns vtr.local advertises 10.0.0.2 (1 of 5, added)\n"
                  "W mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 5)\n"
                      "W mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 5)\n"
                      "W mdns vtr.local advertises " +
                      long_text(3) +
                      " (4 of 5, added)\n"
                      "W mdns vtr.local advertises " +
                      long_text(4) +
                      " (5 of 5, added)\n"
                      "W mdns vtr.local no longer advertises 10.0.0.1\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(5) +
                      "\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(6) + "\n");
  for (std::uint16_t k = 1; k <= 6; ++k)
    CHECK_EQ(naming(lines, long_text(k)), 1u);
}

TEST_CASE("hello-web events twin: the mDNS address lines are logged whole or not at all when the "
          "log's ring is nearly full") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(2), four};
  c.added = {addr(2), {}};
  // The ring holds 64 records: with 59 before, the five lines still fit; with 60, none is
  // logged and the five are counted as drops.
  REQUIRE(address_events::logger_type::config_type::ring_records == 64u);
  std::string lines = address_lines_of(c, "vtr"sv, 59);
  CHECK_EQ(lines, "I mdns vtr.local advertises 10.0.0.2 (1 of 5, added)\n"
                  "I mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(3) +
                      " (4 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(4) + " (5 of 5)\n");
  lines = address_lines_of(c, "vtr"sv, 60);
  CHECK_EQ(lines, "W log dropped 5 records on core 0\n");
}

TEST_CASE("hello-web events twin: an mDNS address line names its address in full whatever the "
          "hostname's length") {
  const std::array<io::ipv6_address, 1> one = {long_v6(1)};
  changed c;
  c.now = {{}, one};
  c.added = {{}, one};
  const std::string label(63, 'v'); // the longest DNS label
  CHECK_EQ(address_lines_of(c, label),
           "I mdns " + label + ".local advertises " + long_text(1) + " (1 of 1, added)\n");
}

TEST_CASE("hello-web events twin: the mDNS address lines say when no address is left, and "
          "name each one lost") {
  const std::array<io::ipv6_address, 1> link_local = {
      io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1)};
  changed c;
  c.lost = {addr(1), link_local};
  CHECK_EQ(address_lines_of(c), "W mdns vtr.local advertises no address\n"
                                "W mdns vtr.local no longer advertises 10.0.0.1\n"
                                "W mdns vtr.local no longer advertises fe80::1\n");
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
  constexpr std::int64_t noon_ns = 1'797'249'600'000'000'000; // 2026-12-14T12:00:00Z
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

namespace {
// A machine whose time before NTP's is not its RTC's.
struct from_host {
  static std::string_view name() noexcept { return "the host"; }
};
} // namespace

TEST_CASE("hello-web events twin: the lines about the time before NTP's name the source that the "
          "host found at boot") {
  using sinks_type = log::sinks<log::recording_sink<8>>;
  set_clock clock;
  web_host::host_events<web::event_log, sinks_type, true, from_host> events(
      clock_ref(clock), sinks_type(log::recording_sink<8>{}));
  using web_host::rtc_seed;
  events.ntp_seeded({.what = rtc_seed::outcome::unreadable, .why = "it has none"});
  events.ntp_seeded({.what = rtc_seed::outcome::implausible, .unix_s = 946'684'800});
  events.ntp_seeded({.what = rtc_seed::outcome::seeded, .unix_s = 1'797'249'600});
  events.ntp_rtc_time(1'797'249'600'000'000'000);
  events.ntp_adjusted({.what = ntp::adjustment::kind::stepped, .step = 0.5}, 0.0, 2);
  (void)events.logger().drain_some(8);
  const auto& said = events.logger().sinks().template get<0>();
  const std::string_view lines[] = {
      "no time from the host (it has none): no time until NTP's",
      "the host's 2000-01-01T00:00:00Z is implausible: no time until NTP's",
      "time from the host: 2026-12-14T12:00:00Z, not synchronized",
      "clock moved from the host's time to NTP's by 500.000 ms",
  };
  REQUIRE(said.size() == std::size(lines));
  char text[128];
  for (std::size_t i = 0; i < std::size(lines); ++i)
    CHECK_EQ(said.message(i, text), lines[i]);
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
                    std::optional<net::legacy::tcp_stream>* out, std::string last_id = {}) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  vtr::lease request;
  if (last_id.empty()) {
    request = request_of(pool, "/log");
  } else { // a reconnecting EventSource's request
    const std::string text = "GET /log HTTP/1.1\r\nHost: vtr.local\r\nLast-Event-ID: " + last_id +
                             "\r\nConnection: close\r\n\r\n";
    request = pool.try_acquire();
    std::memcpy(request.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
  }
  if ((co_await io::write_all(*s, std::move(request), {}, io::write_option::flush)).status)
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
  twin site;
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(site.sim.run(open_log(site.sim.hosts[3]->net, site.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  CHECK_EQ(site.request("/a").code, 404);
  CHECK_EQ(site.request("/b").code, 404);
  CHECK_EQ(site.request("/c").code, 404);
  CHECK_EQ(site.request("/fetch/fail").code, 500);
  std::string text;
  bool found = false;
  REQUIRE(site.sim.run(read_until(*log, site.client_pool, &text, "GET /fetch/fail ", &found),
                       seconds(10)));
  REQUIRE(found);
  const auto a = text.find("GET /a ");
  const auto b = text.find("GET /b ");
  const auto c = text.find("GET /c ");
  const auto threw = text.find("GET /fetch/fail ");
  REQUIRE(a != std::string::npos);
  CHECK(a < b);
  CHECK(b < c);
  CHECK(c < threw);
  // Each a notice (404), its line the console's: the level's letter and the category in
  // their colours.
  const auto line = text.rfind("event:notice\nid:", c);
  REQUIRE(line != std::string::npos);
  CHECK(text.find("\x1b[96mN\x1b[0m", line) < c);
  // The throw an error, its event "err" (amendment A4), never "error", which a browser's
  // EventSource would also hand to onerror.
  const auto error_line = text.rfind("event:", threw);
  REQUIRE(error_line != std::string::npos);
  CHECK_EQ(text.substr(error_line, 13), "event:err\nid:");
  CHECK_EQ(text.find("event:error"), std::string::npos);
  CHECK_EQ(site.env.live_log->streams(), 1u);
  CHECK_EQ(site.env.live_log->dropped(), 0u);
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

// log_stream over `out` and `view`, as the router runs it, for a request with `head`
// (whose fields must outlive the stream).
task<void> stream_to(stalled_out& out, web::host_view& view, http::request_head head = {}) {
  web::event_writer writer(out);
  co_await web::log_stream(writer, view, head);
}

// A head with Last-Event-ID `id`, its field in `field`.
http::request_head with_last_id(http::field& field, std::string_view id) {
  field = {"Last-Event-ID", id};
  http::request_head head;
  head.method = "GET";
  head.target = "/log";
  head.fields = &field;
  head.field_count = 1;
  return head;
}

// The text a live-log stream sends for line `n` of log_line, its id `n`.
std::string line_event(unsigned n) {
  return "event:info\nid:" + std::to_string(n) + "\ndata:line " + std::to_string(n) + "\n\n";
}

// What a stream from a client whose Last-Event-ID is `id` sends first, on a feed of
// `records` lines holding lines 0 to `last`: the text once the stream has sent everything
// it has (its first flush), and the feed's dropped count.
struct resumed {
  std::string text;
  std::uint64_t dropped;
};
resumed resume_with(std::string_view id, std::uint32_t records, unsigned last) {
  twin t;
  web::log_feed feed(t.sim.ex, records);
  web::host_view view;
  view.show_live_log(feed);
  for (unsigned n = 0; n <= last; ++n)
    log_line(feed, n);
  stalled_out out(t.sim.ex);
  out.stalled = false;
  http::field field;
  t.sim.ex.spawn(stream_to(out, view, with_last_id(field, id)));
  (void)t.sim.run_until([&] { return out.flushes >= 1 && feed.streams() == 1; }, seconds(1));
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  resumed got{out.text, feed.dropped()};
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
  CHECK_EQ(feed.streams(), 0u);
  return got;
}

} // namespace

TEST_CASE("hello-web events twin: each live-log line carries its sequence number as its id, "
          "and Last-Event-ID resumes after it while the ring holds it") {
  // Lines 0 to 3 in a ring of 4; the client last read line 1.
  const resumed after1 = resume_with("1", 4, 3);
  CHECK_EQ(after1.text, line_event(2) + line_event(3));
  CHECK_EQ(after1.dropped, 0u);
  // The oldest line the ring holds is 0: an id of 0 resumes at 1, nothing dropped.
  CHECK_EQ(resume_with("0", 4, 3).text, line_event(1) + line_event(2) + line_event(3));
}

TEST_CASE("hello-web events twin: a Last-Event-ID of the feed's last line sends nothing until "
          "the next line") {
  twin t;
  web::log_feed feed(t.sim.ex, 4);
  web::host_view view;
  view.show_live_log(feed);
  for (unsigned n = 0; n <= 3; ++n)
    log_line(feed, n);
  stalled_out out(t.sim.ex);
  out.stalled = false;
  http::field field;
  t.sim.ex.spawn(stream_to(out, view, with_last_id(field, "3")));
  (void)t.sim.run_until([&] { return feed.streams() == 1; }, seconds(1));
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  CHECK_EQ(out.text, std::string{});
  log_line(feed, 4);
  (void)t.sim.run_until([&] { return !out.text.empty(); }, seconds(1));
  CHECK_EQ(out.text, line_event(4));
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
}

TEST_CASE("hello-web events twin: a Last-Event-ID the ring no longer holds gets dropped N, "
          "then the lines it holds") {
  // Lines 0 to 9 in a ring of 4 (it holds 6 to 9); the client last read line 2, so 3, 4
  // and 5 are lost.
  const resumed got = resume_with("2", 4, 9);
  CHECK_EQ(got.text, "event:dropped\ndata:3\n\n" + line_event(6) + line_event(7) + line_event(8) +
                         line_event(9));
  CHECK_EQ(got.dropped, 3u);
  // Line 5 is the last lost: an id of 5 resumes at the oldest held, nothing dropped.
  const resumed at_oldest = resume_with("5", 4, 9);
  CHECK_EQ(at_oldest.text, line_event(6) + line_event(7) + line_event(8) + line_event(9));
  CHECK_EQ(at_oldest.dropped, 0u);
}

TEST_CASE("hello-web events twin: a Last-Event-ID the feed never wrote gets dropped unknown, "
          "then the ring from its oldest line") {
  const std::string unknown_then_all = "event:dropped\ndata:unknown\n\n" + line_event(0) +
                                       line_event(1) + line_event(2) + line_event(3);
  // Lines 0 to 3 written: 4 is the next line's, an id the client cannot have read.
  CHECK_EQ(resume_with("4", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("50", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("18446744073709551615", 4, 3).text, unknown_then_all); // 2^64 - 1
  CHECK_EQ(resume_with("18446744073709551616", 4, 3).text, unknown_then_all); // past 64 bits
  CHECK_EQ(resume_with("1x", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("-1", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("4", 4, 3).dropped, 0u); // not counted: no line was lost here
  // On a feed of 31 lines, ':' and '/' (one past each end of the digits) are not read as
  // 10 or 2^64 - 1, which a feed that long would place at line 10, or past it.
  std::string unknown_then_31 = "event:dropped\ndata:unknown\n\n";
  for (unsigned n = 0; n <= 30; ++n)
    unknown_then_31 += line_event(n);
  CHECK_EQ(resume_with(":", 64, 30).text, unknown_then_31);
  CHECK_EQ(resume_with("/", 64, 30).text, unknown_then_31);
}

TEST_CASE("hello-web events twin: a live-log request with Last-Event-ID resumes after it over "
          "HTTP") {
  twin t;
  // Two requests, so the ring holds their lines; the first stream reads their ids.
  CHECK_EQ(t.request("/a").code, 404);
  CHECK_EQ(t.request("/b").code, 404);
  std::optional<net::legacy::tcp_stream> first;
  REQUIRE(t.sim.run(open_log(t.sim.hosts[3]->net, t.client_pool, &first), seconds(10)));
  REQUIRE(first.has_value());
  std::string text;
  bool found = false;
  REQUIRE(t.sim.run(read_until(*first, t.client_pool, &text, "GET /b ", &found), seconds(10)));
  REQUIRE(found);
  // The id of /a's line, read back from the stream.
  const auto a = text.find("GET /a ");
  REQUIRE(a != std::string::npos);
  const auto id_at = text.rfind("\nid:", a);
  REQUIRE(id_at != std::string::npos);
  const std::string id = text.substr(id_at + 4, text.find('\n', id_at + 1) - id_at - 4);
  first.reset();
  (void)t.sim.run_until([&] { return t.env.live_log->streams() == 0; }, seconds(10));
  // Reconnecting with /a's id: /b's line comes again, /a's does not.
  std::optional<net::legacy::tcp_stream> again;
  REQUIRE(t.sim.run(open_log(t.sim.hosts[3]->net, t.client_pool, &again, id), seconds(10)));
  REQUIRE(again.has_value());
  std::string resumed_text;
  found = false;
  REQUIRE(
      t.sim.run(read_until(*again, t.client_pool, &resumed_text, "GET /b ", &found), seconds(10)));
  REQUIRE(found);
  CHECK_EQ(resumed_text.find("GET /a "), std::string::npos);
  CHECK_EQ(resumed_text.find("event:dropped"), std::string::npos);
}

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
  CHECK_EQ(out.text, line_event(0) + "event:dropped\ndata:16\n\n" + line_event(17) +
                         line_event(18) + line_event(19) + line_event(20));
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
  // The stream's request is logged once it ends, from the client's address.
  CHECK_EQ(t.lines("I http 10.0.0.4 GET /log HTTP/1.1 200 ").size(), 1u);
  CHECK(t.lines("I http :: ").empty());
}

namespace {

// How often `needle` occurs in `text`.
std::size_t occurrences(const std::string& text, std::string_view needle) {
  std::size_t n = 0;
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
    ++n;
  return n;
}

// GET /a and GET /b pipelined on one connection from `client`, the answers read to the
// server's close into `text`.
task<void> pipelined(net::stack& client, buffer_pool& pool, std::string* text) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  constexpr std::string_view both =
      "GET /a HTTP/1.1\r\nHost: vtr.local\r\n\r\n"
      "GET /b HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(both.size())).data(), both.data(), both.size());
  if ((co_await io::write_all(*s, std::move(out), {}, io::write_option::flush)).status)
    co_await read_all(*s, pool, text);
}

// /log over HTTPS from `client`, its own TLS state `tls_side`: the handshake and the
// request, then nothing read until `stop` (the client's TCP window closes). `shaken` once
// the request went.
task<void> stalled_secure_log(net::stack& client, client_tls& tls_side, buffer_pool& pool,
                              io::cancel_token stop, sync::event& done, bool* shaken) {
  auto s = co_await hello_tls::connect_to(client, io::ipv4_endpoint{addr(2), 443});
  if (s) {
    client_tls::connection conn(tls_side.cfg, tls_side.storage);
    tls::stream_state<client_tls::connection, net::tcp_stream> state(
        conn, std::move(*s),
        tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
    if (co_await hello_tls::handshake(state)) {
      io::legacy_stream<decltype(state.handle())> hs(state.handle());
      *shaken =
          (co_await hs.write(request_of(pool, "/log"), io::cancel_token{}, io::write_option::flush))
              .status.has_value();
      (void)co_await done.wait(stop);
    }
    state.close();
    co_await state.quiesce();
  }
}

// Requests "/a" `count` times from host 4, one connection each: how many were not 404s.
unsigned refused_of(twin& site, unsigned count) {
  unsigned refused = 0;
  for (unsigned i = 0; i < count; ++i)
    refused += site.request("/a").code != 404 ? 1u : 0u;
  return refused;
}

} // namespace

TEST_CASE("hello-web events twin: a live-log reader stalled at the TCP level holds one response "
          "buffer, and other connections are served meanwhile") {
  twin site;
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(site.sim.run(open_log(site.sim.hosts[3]->net, site.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  // The client does not read /log. Each request below logs a line the stream sends with a
  // flush of its own: one response buffer each, ACKed later than the next comes. The
  // client's window (8 KiB) and the server's send ring (8 KiB) fill after about 180 lines
  // (about 90 bytes each); then the stream waits on the peer. A stream that kept each
  // flush's buffer until its ACK took the twin's eight response buffers within a few
  // requests, and its next write failed, ending it.
  const time::instant start = site.sim.ex.now();
  CHECK_EQ(refused_of(site, 300), 0u);
  std::string text;
  REQUIRE(site.sim.run(pipelined(site.sim.hosts[3]->net, site.client_pool, &text), seconds(10)));
  CHECK_EQ(occurrences(text, "HTTP/1.1 404 "), 2u); // neither a 503 "no response buffer"
  // Within the server's write_timeout, which ends a stream stalled that long: the client
  // reads again, and the stream goes on past the lines its ring lost meanwhile.
  REQUIRE(site.sim.ex.now() - start < seconds(20));
  CHECK_EQ(site.env.live_log->streams(), 1u);
  std::string seen;
  bool found = false;
  REQUIRE(site.sim.run(read_until(*log, site.client_pool, &seen, "event:dropped", &found),
                       seconds(10)));
  CHECK(found);
  CHECK(site.env.live_log->dropped() > 0u);
}

TEST_CASE("hello-web events twin: a live-log client that stops acknowledging holds its stream "
          "until the write timeout, and other connections are served meanwhile") {
  twin site;
  auto& gone = site.sim.add_host(5); // the client whose ACKs stop reaching the server
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(site.sim.run(open_log(gone.net, site.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 1; }, seconds(1));
  REQUIRE(site.env.live_log->streams() == 1u);
  gone.port.set_egress_delay(seconds(86'400)); // a black hole: nothing it sends arrives
  const time::instant start = site.sim.ex.now();
  // Lines the stream sends and never sees acknowledged: copied into the send ring (each
  // shorter than a segment), so no response buffer stays with them.
  CHECK_EQ(refused_of(site, 300), 0u);
  std::string text;
  REQUIRE(site.sim.run(pipelined(site.sim.hosts[3]->net, site.client_pool, &text), seconds(10)));
  CHECK_EQ(occurrences(text, "HTTP/1.1 404 "), 2u); // neither a 503 "no response buffer"
  CHECK_EQ(site.env.live_log->streams(), 1u);
  // The stream's write waits on the peer until the server's write_timeout (30 s) ends it;
  // its connection's buffers go back with it, and the server goes on serving.
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 0; }, seconds(120));
  const time::duration held = site.sim.ex.now() - start;
  CHECK_EQ(site.env.live_log->streams(), 0u);
  CHECK(held >= seconds(30));
  CHECK(held < seconds(40)); // the write timeout's, long before TCP's retransmissions give up
  CHECK_EQ(refused_of(site, 10), 0u);
  CHECK_EQ(site.env.server->response_refusals, 0u);
}

TEST_CASE("hello-web events twin: a live-log reader stalled at the TCP level over HTTPS holds "
          "no more, and other connections are served meanwhile") {
  twin site;
  client_tls stalled_tls(site.sim.ex, authenticator{test_root()});
  io::cancel_source stop;
  sync::event done(site.sim.ex);
  bool shaken = false;
  site.sim.ex.spawn(stalled_secure_log(site.sim.hosts[3]->net, stalled_tls, site.client_pool,
                                       stop.token(), done, &shaken));
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 1; }, seconds(10));
  REQUIRE(shaken);
  REQUIRE(site.env.live_log->streams() == 1u);
  const time::instant start = site.sim.ex.now();
  CHECK_EQ(refused_of(site, 300), 0u);
  CHECK_EQ(site.request_secure("/a").code, 404);
  std::string text;
  REQUIRE(site.sim.run(pipelined(site.sim.hosts[3]->net, site.client_pool, &text), seconds(10)));
  CHECK_EQ(occurrences(text, "HTTP/1.1 404 "), 2u); // neither a 503 "no response buffer"
  // Still stalled (within write_timeout), never having been ended for want of a buffer.
  REQUIRE(site.sim.ex.now() - start < seconds(20));
  CHECK_EQ(site.env.live_log->streams(), 1u);
  stop.request_cancel();
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 0; }, seconds(10));
}
