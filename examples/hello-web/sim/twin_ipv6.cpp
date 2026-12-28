// hello-web's twin on IPv6 (web::ipv6, decision 0108 items 29 and 30): hello.cpp, unchanged,
// on the simulated host of a dual-stack segment and of an IPv6-only one. A router advertises
// the prefix for SLAAC with the Other flag, host 1 answers DHCPv6 Information-requests with
// its DNS server (ipv6_link.hpp) and serves DNS on a dual-stack socket, the NTP servers
// (ntp_servers.hpp) have IPv6 addresses named by AAAA records, host 4 is the client. On the
// IPv6-only segment no host has an IPv4 address: everything (DNS, NTP, HTTP, mDNS) is IPv6.
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/mdns_option.hpp>
#include <vtr/web_host/ntp_service.hpp>

#include "ipv6_link.hpp"
#include "logged.hpp"
#include "now_json.hpp"
#include "ntp_servers.hpp"
#include "read_all.hpp"

using namespace vtr;
using namespace vtr::time;
using hello_twin::ntp_role;
using hello_twin::on_prefix;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

using mdns_resolver = dns::resolver<net::legacy::udp6_socket_source, exec::executor, 4>;

// GET `path` from `to` (Connection: close), the response read to its end: the status code
// (0: no response) and the body. Mirrored in events6_twin_test.cpp: change both.
task<void> get(net::stack& client, buffer_pool& pool, io::ipv6_endpoint to, std::string path,
               int* code, std::string* body) {
  net::legacy::tcp6_stream_source streams(net::tcp6_stream_source{&client});
  auto s = co_await streams.connect(to, {});
  if (!s)
    co_return;
  const std::string request =
      "GET " + path + " HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  co_await hello_twin::read_all(*s, pool, &text);
  if (!text.starts_with("HTTP/1.1 "))
    co_return;
  *code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  *body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

// `name`'s records of `type` from the responder at `responder` (a legacy unicast query to
// port 5353, RFC 6762 6.7).
task<void> lookup(mdns_resolver& resolver, const char* name, std::uint16_t type, dns::result* out) {
  *out = co_await resolver.resolve(name, type);
}

// Whether `a` is on the twin's prefix (SLAAC formed it from the router's advertisement).
bool on_twin_prefix(const io::ipv6_address& a) {
  return std::memcmp(a.bytes.data(), hello_twin::prefix6.bytes.data(), 8) == 0;
}

struct twin6 {
  // `v4`: the segment is dual-stack (every host has its IPv4 address too); otherwise
  // IPv6-only. `answers_dhcp6` false: no DHCPv6 server on the link (the RA's Other flag
  // stays set). `advertises` false: the router is silent until advertise().
  explicit twin6(bool v4, std::uint64_t seed = 1, sim::link_config link = {},
                 std::initializer_list<ntp_role> roles = {}, bool answers_dhcp6 = true,
                 bool advertises = true)
      : env(random::key{seed, 6}), sim(seed, link), router(sim.seg) {
    sim.add_host(1, v4);
    sim.add_host(2, v4);
    sim.add_host(4, v4);
    REQUIRE(sim.hosts[0]->net.add_ipv6_address(on_prefix(1)));
    dns_socket.emplace(sim.hosts[0]->net.udp6_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    if (answers_dhcp6)
      sim.ex.spawn(hello_twin::dhcp6_server(sim.hosts[0]->net, on_prefix(1), dhcp6, stop.token()));
    if (advertises)
      advertise();
    if (roles.size() != 0)
      servers.emplace(sim, script, 10, roles, stop.token(), 60, v4);
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = v4 ? addr(1) : io::ipv4_address{}; // IPv6-only: DHCPv6's alone
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  // Starts the router's advertisements.
  void advertise() { sim.ex.spawn(router.run(sim.ex, stop.token())); }
  ~twin6() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
    if (dns_socket)
      dns_socket->close();
  }
  // Runs until the host has its SLAAC address and DHCPv6's DNS server, at most `limit`.
  bool configured(duration limit = seconds(30)) {
    return sim.run_until(
        [&] { return env.ipv6->global() != io::ipv6_address{} && env.ipv6->dns_count == 1; },
        limit);
  }
  [[nodiscard]] io::ipv6_address slaac() const { return env.ipv6->global(); }
  // GET `path` from the client over `to`: the status code and the body.
  std::pair<int, std::string> request(io::ipv6_endpoint to, std::string path) {
    int code = 0;
    std::string body;
    REQUIRE(sim.run(get(sim.hosts[2]->net, client_pool, to, std::move(path), &code, &body),
                    seconds(120)));
    return {code, body};
  }
  // `name`'s records of `type` from the application host's mDNS responder, asked over IPv6.
  dns::result resolve_mdns(const char* name, std::uint16_t type) {
    net::legacy::udp6_socket_source sockets(net::udp6_socket_source{&sim.hosts[2]->net});
    mdns_resolver resolver(sockets, sim.ex, resolver_pool, dns::config{.seed = random::key{7, 7}});
    const io::ipv6_endpoint responder{slaac(), vtr::mdns::port};
    resolver.set_servers(std::span(&responder, 1));
    dns::result out;
    REQUIRE(sim.run(lookup(resolver, name, type, &out), seconds(60)));
    return out;
  }
  // What the event log recorded so far, each as "LEVEL CATEGORY MESSAGE" (logged.hpp).
  std::vector<std::string> logged() {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    return hello_twin::logged_lines(env.log);
  }
  // The recorded lines that start with `prefix`.
  std::vector<std::string> logged_lines(std::string_view prefix) {
    std::vector<std::string> out;
    for (const std::string& line : logged())
      if (line.starts_with(prefix))
        out.push_back(line);
    return out;
  }

  // The pools and the environment (which owns the application's) before the network.
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<2048, 8> resolver_pool;
  fixed_buffer_pool<4096, 32> client_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim;
  hello_twin::ipv6_router router;
  hello_twin::dhcp6_server_stats dhcp6;
  std::optional<net::udp6_socket> dns_socket;
  dns::testing::server_script script;
  io::cancel_source stop;
  std::optional<hello_twin::basic_ntp_servers<hello_twin::twin_network, true>> servers;
  int started = -1;
};

constexpr std::initializer_list<ntp_role> four = {ntp_role::answer, ntp_role::answer,
                                                  ntp_role::answer, ntp_role::answer};

} // namespace

TEST_CASE("hello-web IPv6 twin: on a dual-stack link the host forms its SLAAC address, takes "
          "DHCPv6's DNS server, and serves / over both families") {
  twin6 t(true);
  REQUIRE(t.started == 0);
  REQUIRE(t.env.ipv6 != nullptr);
  REQUIRE(t.configured());
  CHECK(on_twin_prefix(t.slaac()));
  CHECK(t.env.ipv6->dns_servers()[0] == on_prefix(1));
  // Stateless: Information-requests (the RA's Other flag), no Solicit.
  CHECK(t.env.dhcp6->information_requests >= 1u);
  CHECK_EQ(t.env.dhcp6->solicits, 0u);
  CHECK(t.dhcp6.replies >= 1u);
  const auto over6 = t.request({t.slaac(), 80}, "/");
  CHECK_EQ(over6.first, 200);
  CHECK_EQ(over6.second, "Hello from vtr!\n"sv);
  // The same listener takes IPv4 (a dual-stack listener: the client is seen mapped).
  const auto over4 = t.request({io::ipv6_address::mapped(addr(2)), 80}, "/items/1");
  CHECK_EQ(over4.first, 200);
  CHECK_EQ(over4.second, R"({"id":1,"name":"serve"})"sv);
  // The request lines name the peer: the client's IPv6 address, compressed; the mapped
  // IPv4 client as IPv4.
  // The ends (a request's start, "I http > ...", names the same peer; its "sending" step,
  // "I http ~ ...", none).
  std::vector<std::string> lines6;
  for (std::string& line : t.logged_lines("I http "))
    if (!line.starts_with("I http > ") && !line.starts_with("I http ~ "))
      lines6.push_back(std::move(line));
  REQUIRE(lines6.size() == 2u);
  const std::string_view first = lines6[0];
  const std::size_t gap = first.find(' ', 7);
  REQUIRE(gap != std::string_view::npos);
  const auto peer6 = io::parse_ipv6(first.substr(7, gap - 7));
  REQUIRE(peer6.has_value());
  CHECK(!peer6->is_v4_mapped());
  char compressed[46];
  CHECK_EQ(first.substr(7, gap - 7), std::string_view(compressed, io::format(*peer6, compressed)));
  CHECK(first.substr(gap).starts_with(" GET / HTTP/1.1 200 "));
  CHECK(lines6[1].starts_with("I http 10.0.0.4 GET /items/1 HTTP/1.1 200 "));
}

namespace {
// The columns a console gives `text`: one per byte that does not continue a UTF-8 sequence.
std::size_t columns_of(std::string_view text) {
  std::size_t n = 0;
  for (const char c : text)
    n += (static_cast<unsigned char>(c) & 0xc0) != 0x80 ? 1 : 0;
  return n;
}
} // namespace

TEST_CASE("hello-web IPv6 twin: a request line too long for the console has its path cut, and "
          "still names the peer, status and time") {
  twin6 t(true);
  REQUIRE(t.started == 0);
  REQUIRE(t.configured());
  // 30 backslashes (each logged as `\x5c`, four columns) and 30 letters.
  const std::string path = "/" + std::string(30, '\\') + std::string(30, 'a');
  CHECK_EQ(t.request({t.slaac(), 80}, path).first, 404);
  CHECK_EQ(t.request({t.slaac(), 80}, "/" + std::string(8, 'b')).first, 404);
  const auto lines = t.logged_lines("N http ");
  REQUIRE(lines.size() == 2u);
  // "N http " is the record's prefix here, and the time after the status is the twin's
  // (logged.hpp); on the console the 20-column time, level and category come first, then an
  // operation's mark, id and time (web_host's operation_columns), so the message has the 80
  // columns less those.
  const std::string_view line = std::string_view(lines[0]).substr(7);
  const std::string_view cut = line.substr(0, line.rfind(" 404 ") + 4);
  CHECK(columns_of(cut) <= 80u - 18u);
  CHECK(cut.find(" GET /\\x5c") != std::string_view::npos);
  CHECK(cut.ends_with("\\x5c... HTTP/1.1 404")); // cut between escapes
  const std::size_t gap = cut.find(' ');
  REQUIRE(gap != std::string_view::npos);
  CHECK(io::parse_ipv6(cut.substr(0, gap)).has_value()); // the peer kept whole
  CHECK(line.ends_with(" us") || line.ends_with(" ms") || line.ends_with(" s"));
  // One that fits is not cut.
  const std::string fits = lines[1].substr(lines[1].find(" GET "));
  CHECK_EQ(fits.substr(0, fits.find(" 404 ") + 5),
           " GET /" + std::string(8, 'b') + " HTTP/1.1 404 ");
}

TEST_CASE("hello-web IPv6 twin: on an IPv6-only link the pool's name resolves AAAA through "
          "DHCPv6's DNS server and the clock is set over IPv6") {
  twin6 t(false, 1, {}, four);
  REQUIRE(t.configured());
  CHECK(t.env.stack->interface().address == io::ipv4_address{});
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->steps > 0; }, seconds(120)));
  const auto st = t.env.clock->status();
  REQUIRE(st.source_count == 4);
  for (std::size_t i = 0; i < st.source_count; ++i) {
    CHECK(!st.sources[i].server.is_v4());
    CHECK(on_twin_prefix(st.sources[i].server.address()));
  }
  // Every query was AAAA or A, to the DNS server DHCPv6 named.
  CHECK(t.script.replies >= 1u);
  const auto now = t.request({t.slaac(), 80}, "/now");
  CHECK_EQ(now.first, 200);
  // NTP's time, over IPv6.
  CHECK_EQ(hello_twin::quality_of(now.second), "synchronized stratum 2");
  CHECK(hello_twin::unix_ms_of(now.second) > 0);
}

TEST_CASE("hello-web IPv6 twin: on a dual-stack link NTP takes AAAA records first and polls "
          "over IPv6, the IPv4 DNS server asked as a mapped address") {
  twin6 t(true, 1, {}, four);
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->steps > 0; }, seconds(120)));
  const auto st = t.env.clock->status();
  REQUIRE(st.source_count == 4);
  for (std::size_t i = 0; i < st.source_count; ++i)
    CHECK(on_twin_prefix(st.sources[i].server.address()));
  CHECK_EQ(t.request({t.slaac(), 80}, "/now").first, 200);
}

TEST_CASE("hello-web IPv6 twin: the event log records the IPv6 address, DHCPv6's DNS server and "
          "the pool's IPv6 sources") {
  twin6 t(false, 1, {}, four);
  REQUIRE(t.configured());
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->steps > 0; }, seconds(120)));
  char text[48];
  const std::string slaac(text, io::format(t.slaac(), text));
  const auto addresses = t.logged_lines("I net IPv6 address ");
  // The link-local address and the SLAAC one, each once (in the watch's order: sorted).
  REQUIRE(addresses.size() == 2);
  CHECK_EQ(addresses[0], "I net IPv6 address " + slaac);
  CHECK(addresses[1].starts_with("I net IPv6 address fe80::"));
  CHECK_EQ(t.logged_lines("I dhcp DHCPv6 DNS server "),
           std::vector<std::string>{"I dhcp DHCPv6 DNS server 2001:db8:76::1"});
  CHECK(!t.logged_lines("I dns AAAA pool.ntp.org → 2001:db8:76::").empty());
  CHECK_EQ(t.logged_lines("I ntp 2001:db8:76::a added").size(), 1u);
  // The names have no A records here: an answer, not a warning.
  CHECK(!t.logged_lines("I dns A pool.ntp.org: no records of the type").empty());
  // The pool waits for DHCPv6's DNS server: no lookup fails for want of one.
  for (const auto& line : t.logged_lines("W "))
    CHECK((line.starts_with("W dns A time.home.arpa: no such name ") || // then the lookup's time
           line.starts_with("W dns AAAA time.home.arpa: no such name ")));
}

TEST_CASE("hello-web IPv6 twin: without an IPv4 address the status line shows the SLAAC "
          "address") {
  twin6 t(false);
  REQUIRE(t.env.status_line != nullptr);
  std::array<char, 128> out{};
  const std::string before(t.env.status_line(t.env.status_part, out));
  CHECK(before.starts_with("vtr  no address  up 0:00:00"));
  REQUIRE(t.configured());
  char text[48];
  const std::string slaac(text, io::format(t.slaac(), text));
  const std::string after(t.env.status_line(t.env.status_part, out));
  CHECK(after.starts_with("vtr  " + slaac + "  up 0:00:"));
  CHECK(after.ends_with("  requests 0  ntp not synchronized"));
}

TEST_CASE("hello-web IPv6 twin: mDNS answers vtr.local's AAAA with the SLAAC address and A with "
          "the IPv4 one, and its states are logged") {
  twin6 t(true);
  REQUIRE(t.configured());
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 1; }, seconds(10)));
  // The SLAAC address arrives after the IPv4 one: the responder probes and announces again
  // with it, and only then does its AAAA set hold it.
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 2; }, seconds(10)));
  const dns::result aaaa = t.resolve_mdns("vtr.local", dns::type_aaaa);
  REQUIRE(aaaa.code == dns::status::ok);
  std::vector<io::ipv6_address> found;
  for (std::size_t i = 0; i < aaaa.count; ++i)
    found.push_back(aaaa.v6(i));
  CHECK(std::ranges::find(found, t.slaac()) != found.end());
  const dns::result a = t.resolve_mdns("vtr.local", dns::type_a);
  REQUIRE(a.code == dns::status::ok);
  REQUIRE(a.count == 1);
  CHECK(a.v4(0) == addr(2));
  // The second announcement's round (two announcements a second apart, RFC 6762 8.3) ends
  // in serving.
  (void)t.sim.run_until([] { return false; }, seconds(3));
  CHECK(t.logged_lines("W mdns ").empty());
  // Each round's cause just before its probing, as the whole set: the IPv4 address, then
  // the SLAAC one with the link-local address that came at the same read, both named and
  // marked (the SLAAC one first: the responder's order is the addresses' bytes); then
  // serving.
  char text[46];
  const std::string slaac(text, io::format(t.slaac(), text));
  const auto ll_lines = t.logged_lines("I net IPv6 address fe80:");
  REQUIRE(!ll_lines.empty());
  const std::string ll = ll_lines[0].substr(19);
  // Each probing a claim of the name (an operation); the change cancels the first.
  std::string seen;
  for (const std::string& line : t.logged_lines("I mdns "))
    seen +=
        (line.starts_with("I mdns vtr.local serving ") ? "I mdns vtr.local serving" : line) + "\n";
  // Each probe waits the probe interval for the next step (decision 0244 amendment A4),
  // which the next line ends.
  const std::string waits = "I mdns = timer, 250 ms left\n";
  const std::string round = "I mdns > claim vtr.local\nI mdns ~ probe 1 of 3\n" + waits +
                            "I mdns ~ probe 2 of 3\n" + waits + "I mdns ~ probe 3 of 3\n" + waits +
                            "I mdns ~ announcing\n";
  CHECK_EQ(seen, "I mdns vtr.local advertises 10.0.0.2 (1 of 1, added)\n" + round +
                     "I mdns vtr.local advertises 10.0.0.2 (1 of 3)\n"
                     "I mdns vtr.local advertises " +
                     slaac +
                     " (2 of 3, added)\n"
                     "I mdns vtr.local advertises " +
                     ll +
                     " (3 of 3, added)\n"
                     "I mdns < cancelled\n" +
                     round + "I mdns vtr.local serving\n");
}

TEST_CASE("hello-web IPv6 twin: a SLAAC address that arrives after vtr.local is served is "
          "probed and announced at once, and the status line shows no link-local address") {
  twin6 t(false, 1, {}, {}, true, false); // the router silent until the name is served
  REQUIRE(t.sim.run_until(
      [&] { return t.env.mdns->announcements >= 2 && t.env.ipv6->address_count >= 1; },
      seconds(10)));
  (void)t.sim.run_until([] { return false; }, seconds(3)); // past the announcements
  REQUIRE(!t.logged_lines("I mdns vtr.local serving").empty());
  // A link-local address alone is no address for the status line.
  std::array<char, 128> out{};
  const std::string link_local(t.env.status_line(t.env.status_part, out));
  CHECK(link_local.starts_with("vtr  no address  up "));
  const auto probes = t.env.mdns->probes;
  t.advertise();
  REQUIRE(t.sim.run_until([&] { return t.slaac() != io::ipv6_address{}; }, seconds(10)));
  // The watch saw it (within its period); the responder was told and probes within its
  // initial delay, with no query or other packet to wake it.
  const instant seen = t.sim.ex.now();
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->probes > probes; }, seconds(10)));
  CHECK(t.sim.ex.now() - seen <= milliseconds(250));
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 4; }, seconds(10)));
  const dns::result aaaa = t.resolve_mdns("vtr.local", dns::type_aaaa);
  REQUIRE(aaaa.code == dns::status::ok);
  bool has_slaac = false;
  for (std::size_t i = 0; i < aaaa.count; ++i)
    has_slaac |= aaaa.v6(i) == t.slaac();
  CHECK(has_slaac);
  // The cause and the whole set (it and the link-local address), each named in full.
  char text[46];
  const std::string slaac(text, io::format(t.slaac(), text));
  const auto ll_lines = t.logged_lines("I net IPv6 address fe80:");
  REQUIRE(!ll_lines.empty());
  const std::string ll = ll_lines[0].substr(19);
  const auto changes = t.logged_lines("I mdns vtr.local advertises ");
  REQUIRE(changes.size() >= 2u);
  CHECK_EQ(changes[changes.size() - 2],
           "I mdns vtr.local advertises " + slaac + " (1 of 2, added)");
  CHECK_EQ(changes.back(), "I mdns vtr.local advertises " + ll + " (2 of 2)");
}

TEST_CASE("hello-web IPv6 twin: on an IPv6-only link mDNS answers AAAA and has no A record") {
  twin6 t(false);
  REQUIRE(t.configured());
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 1; }, seconds(10)));
  const dns::result aaaa = t.resolve_mdns("vtr.local", dns::type_aaaa);
  REQUIRE(aaaa.code == dns::status::ok);
  bool has_slaac = false;
  for (std::size_t i = 0; i < aaaa.count; ++i)
    has_slaac |= aaaa.v6(i) == t.slaac();
  CHECK(has_slaac);
  const dns::result a = t.resolve_mdns("vtr.local", dns::type_a);
  CHECK_EQ(a.count, 0u);
}

TEST_CASE("hello-web IPv6 twin: on a lossy, duplicating, reordering link the host still forms "
          "its address, takes DHCPv6's DNS server and answers over IPv6") {
  const sim::link_config faults{
      .latency = microseconds(200), .jitter = microseconds(400), .loss = 0.05, .duplicate = 0.02};
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    twin6 t(false, seed, faults);
    REQUIRE(t.configured(seconds(120)));
    CHECK_EQ(t.request({t.slaac(), 80}, "/").first, 200);
  }
}

TEST_CASE("hello-web IPv6 twin: with no DHCPv6 server on an IPv6-only link the host serves over "
          "its SLAAC address, the pool asks no one, and the Information-requests back off") {
  twin6 t(false, 1, {}, four, false);
  REQUIRE(t.sim.run_until([&] { return t.slaac() != io::ipv6_address{}; }, seconds(30)));
  CHECK_EQ(t.request({t.slaac(), 80}, "/").first, 200);
  (void)t.sim.run_until([] { return false; }, seconds(300));
  CHECK_EQ(t.env.ipv6->dns_count, 0u);
  // One Information-request exchange, still retransmitting (RFC 8415 18.2.6: from INF_TIMEOUT
  // doubling towards INF_MAX_RT), never over the rate limit: not a spin.
  CHECK_EQ(t.env.dhcp6->information_requests, 1u);
  CHECK_EQ(t.env.dhcp6->replies, 0u);
  CHECK_EQ(t.env.dhcp6->rate_limited, 0u);
  // No server to ask: no lookup sent, no failure logged, no time.
  CHECK_EQ(t.script.queries, 0u);
  CHECK(t.logged_lines("W dns ").empty());
  CHECK_EQ(t.env.ntp->steps, 0u);
  CHECK_EQ(t.request({t.slaac(), 80}, "/now").first, 503);
}

// The UEFI host sizes its stack this way (uefi_services.hpp): web::ipv6's needs add the
// IPv6 address table (none without it) and DHCPv6's socket.
TEST_CASE("hello-web IPv6 twin: a native host's stack limits add web::ipv6's address table and "
          "socket") {
  const net::stack_limits base{}; // at run time, as a stack's limits are
  constexpr auto needs = web_host::needs_of<web::ipv6, web::mdns>;
  const net::stack_limits sized = web_host::with_needs(base, needs);
  CHECK_EQ(needs.ipv6_addresses, web::ipv6::addresses);
  CHECK_EQ(needs.udp_sockets, 2u);
  CHECK_EQ(sized.ipv6_addresses, base.ipv6_addresses + web::ipv6::addresses);
  CHECK_EQ(web_host::needs_of<web::mdns>.ipv6_addresses, 0u);
}
