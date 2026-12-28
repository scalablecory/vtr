// hello-web's twin over HTTP/3: hello.cpp (web::https{}, web::h2{} and web::h3{}) on the
// simulated web host, its pages fetched over QUIC on UDP 443 (TLS 1.3 with ALPN "h3",
// the self-signed leaf accepted by its key's pin, as twin_https.cpp's clients do) by
// http3::testing::client on host 4, with fixed seeds and link faults; the Alt-Svc each TCP
// port announces, over IPv4 and over IPv6; HTTP/3 at the SLAAC address a router's
// advertisement gives (ipv6_link.hpp) on the same dual-stack socket as at the IPv4 one
// (decision 0108 items 14 and 29); the awaited, pulling and streaming routes over HTTP/3;
// and a refused allocation answered at once.
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/web/ntp.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/self_signed.hpp>
#include <vtr/x509/certificate.hpp>

#include "h2_frames.hpp"
#include "h3_client.hpp"
#include "ipv6_link.hpp"
#include "read_all.hpp"
#include "tls_client.hpp"
#include "twin.hpp"
#include <hello_web/waterfall_js.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

using hello_h3::client_session;
using hello_h3::client_storage;
using hello_h3::exchange;
using hello_h3::fetch;
using hello_h3::fetched;
using hello_h3::get;
using hello_h3::pinned;
using hello_h3::quic_client;
using hello_h3::socket_type;

// GET `path` over plain HTTP on `to` (tls_client.hpp's get, over either family).
template <class Endpoint>
task<void> get_plain(net::stack& client, buffer_pool& pool, Endpoint to, std::string path,
                     hello_tls::reply* out) {
  auto s = co_await hello_tls::connect_to(client, to);
  if (!s)
    co_return;
  const auto sent = co_await io::write_all(*s, hello_tls::request_of(pool, path),
                                           io::cancel_token{}, io::write_option::flush);
  if (!sent.status)
    co_return;
  std::string text;
  co_await hello_twin::read_all(*s, pool, &text);
  hello_tls::parse_reply(text, out);
}

// hello's twin with a QUIC client beside it.
struct h3_twin : hello_twin::twin {
  explicit h3_twin(std::uint64_t seed = 1, sim::link_config link = {},
                   void (*on_arenas)(alloc::arena_memory&) = nullptr)
      : hello_twin::twin(seed, link, {}, std::nullopt, true, web_host::default_arena_page_bytes,
                         on_arenas),
        client(sim.ex) {
    REQUIRE(started == 0);
    REQUIRE(env.identity != nullptr);
    REQUIRE(env.h3 != nullptr);
    client.auth.pin = std::string(env.identity->pin());
  }
  // `requests` over one QUIC connection, each to its end; the exchanges as they ended.
  std::deque<exchange> fetch_all(std::deque<exchange> requests, duration limit = seconds(60)) {
    return fetch_all_to(io::ipv4_endpoint{addr(2), 443}, std::move(requests), limit);
  }
  // As fetch_all, to `to`.
  template <class Endpoint>
  std::deque<exchange> fetch_all_to(Endpoint to, std::deque<exchange> requests,
                                    duration limit = seconds(60)) {
    http3::testing::client app;
    app.requests = std::move(requests);
    fetched seen;
    sim.ex.spawn(fetch(sim.hosts[2]->net, sim.ex, client, app, to, stop.token(), &seen));
    REQUIRE(sim.run_until([&] { return seen.ended; }, limit));
    advertised = seen.advertised;
    return std::move(app.requests);
  }
  // A router advertising the twin's prefix (ipv6_link.hpp), the client host given an
  // address on it: the application's SLAAC address once it has formed (at most 30 s).
  io::ipv6_address advertise() {
    REQUIRE(sim.hosts[2]->net.add_ipv6_address(hello_twin::on_prefix(4)));
    router.emplace(sim.seg);
    sim.ex.spawn(router->run(sim.ex, stop.token()));
    REQUIRE(sim.run_until([&] { return env.ipv6->global() != io::ipv6_address{}; }, seconds(30)));
    return env.ipv6->global();
  }
  quic_client client;
  std::optional<hello_twin::ipv6_router> router; // advertise's
  std::uint64_t advertised = 0;                  // the last fetch's server max_udp_payload_size
};

} // namespace

TEST_CASE("hello-web h3 twin: one table answers over HTTP/3, pages, JSON and /metrics") {
  h3_twin host;
  const auto got = host.fetch_all({get("/"), get("/items/2"), get("/items/7"), get("/metrics")});
  REQUIRE(got.size() == 4);
  CHECK_EQ(got[0].status, 200u);
  CHECK_EQ(got[0].response_body, "Hello from vtr!\n"sv);
  CHECK_EQ(got[1].status, 200u);
  CHECK_EQ(got[1].response_body, R"({"id":2,"name":"ship"})"sv);
  CHECK_EQ(got[2].status, 404u);
  CHECK_EQ(got[3].status, 200u);
  CHECK(got[3].response_body.find(R"("uptime_s":)") != std::string::npos);
  for (const auto& x : got) {
    CHECK(x.done);
    CHECK(!x.reset);
    CHECK(!x.malformed);
    CHECK(x.field("alt-svc").empty()); // nothing is announced over HTTP/3
  }
  CHECK_EQ(host.env.h3->connections, 1u);
  CHECK_EQ(host.env.h3->requests, 4u);
  CHECK_EQ(host.env.h3->responses, 4u);
  CHECK_EQ(host.client.auth.accepted, 1u);
  // The host's receive limit is its datagram pool's buffers (web_host::h3_side's 2048),
  // not the 1200 octets it sends.
  CHECK_EQ(host.advertised, 2048u);
}

TEST_CASE("hello-web h3 twin: /metrics counts HTTP/3's answers in their own row, its refusals "
          "and its service's counters") {
  h3_twin host;
  // A 200, a 404 and a field section past HTTP/3's limit, which the connection answers 431
  // itself.
  exchange big = get("/");
  const std::string value(17000, 'v');
  REQUIRE(value.size() > http3::config{}.max_field_section_size);
  big.fields = {{"x-big", value}};
  const auto first = host.fetch_all({get("/"), get("/items/7"), big});
  REQUIRE(first.size() == 3);
  CHECK_EQ(first[0].status, 200u);
  CHECK_EQ(first[1].status, 404u);
  CHECK_EQ(first[2].status, 431u);
  const auto doc = host.fetch_all({get("/metrics")});
  REQUIRE(doc[0].status == 200u);
  const std::string& body = doc[0].response_body;
  CHECK(body.find(R"("http2":{"1xx":0,"2xx":0,"3xx":0,"4xx":0,"5xx":0,"bad_requests":0},)"
                  R"("http3":{"1xx":0,"2xx":1,"3xx":0,"4xx":1,"5xx":0,"bad_requests":1},)") !=
        std::string::npos);
  CHECK(body.find(R"("h3":{"connections":2,"refused_connections":0,"refused_requests":0,)"
                  R"("slot_refusals":0,"no_datagram_buffer":0})") != std::string::npos);
  CHECK_EQ(host.env.h3->protocol_answers, 1u);
}

TEST_CASE("hello-web h3 twin: port 80 announces h3 then h2 by Alt-Svc, TCP 443 h3 alone") {
  h3_twin host;
  const auto plain = host.request("/");
  CHECK_EQ(plain.code, 200);
  CHECK(plain.head.find("\r\nAlt-Svc: h3=\":443\"; ma=86400, h2=\":443\"; ma=86400\r\n") !=
        std::string::npos);
  using tls_side_type = hello_tls::client_tls<pinned, web_host::uptime_clock<exec::executor>>;
  tls_side_type tls_side(host.sim.ex, pinned{});
  tls_side.auth.pin = std::string(host.env.identity->pin());
  hello_tls::reply secure;
  fixed_buffer_pool<4096, 8> pool;
  REQUIRE(host.sim.run(hello_tls::get_secure(host.sim.hosts[2]->net, pool, tls_side,
                                             io::ipv4_endpoint{addr(2), 443}, "/", &secure),
                       seconds(120)));
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  CHECK(secure.head.find("\r\nAlt-Svc: h3=\":443\"; ma=86400\r\n") != std::string::npos);
  CHECK(secure.head.find("h2=") == std::string::npos);
}

TEST_CASE("hello-web h3 twin: on port 80 a request is its connection's and ends when its "
          "response is sent, before the next request on the connection starts") {
  h3_twin host;
  std::string raw;
  // Two pipelined requests through the Alt-Svc wrapper (announced_handler) on port 80.
  REQUIRE(host.sim.run(hello_twin::converse(host.sim.hosts[2]->net, host.client_pool,
                                            "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n"
                                            "GET /time.json HTTP/1.1\r\nHost: vtr.local\r\n"
                                            "Connection: close\r\n\r\n",
                                            &raw),
                       seconds(120)));
  CHECK(raw.find("HTTP/1.1 200") != std::string::npos);
  const std::vector<std::string> lines = host.logged();
  std::size_t first_end = lines.size(), second_start = lines.size(), closed = 0;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].starts_with("I http 10.0.0.4 GET / HTTP/1.1 200 "))
      first_end = i;
    if (lines[i].starts_with("I http > 10.0.0.4 GET /time.json HTTP/1.1"))
      second_start = i;
    closed += lines[i].starts_with("I net closed after 2 requests ") ? 1 : 0;
  }
  CHECK_EQ(closed, std::size_t{1}); // both requests counted on their connection
  REQUIRE(first_end < lines.size());
  REQUIRE(second_start < lines.size());
  CHECK(first_end < second_start); // ended when written, not held to the connection's close
}

namespace {
// The lines of `lines` that start with `prefix`.
std::size_t count_of(const std::vector<std::string>& lines, std::string_view prefix) {
  std::size_t n = 0;
  for (const std::string& line : lines)
    n += line.starts_with(prefix) ? 1 : 0;
  return n;
}
} // namespace

TEST_CASE("hello-web h3 twin: an HTTP/3 connection's handshake is an operation, from its first "
          "Initial to its confirmation") {
  h3_twin host;
  const auto got = host.fetch_all({get("/")});
  REQUIRE(got.size() == 1);
  CHECK_EQ(got[0].status, 200u);
  const std::vector<std::string> lines = host.logged();
  CHECK_EQ(count_of(lines, "I tls > QUIC handshake from 10.0.0.4"), std::size_t{1});
  CHECK_EQ(count_of(lines, "I tls handshake, ALPN h3 "), std::size_t{1});
  CHECK_EQ(count_of(lines, "W tls handshake failed"), std::size_t{0});
}

TEST_CASE("hello-web h3 twin: an HTTP/3 connection is an operation, the parent of its handshake "
          "and of its requests, each request ending when its response's FIN went out") {
  constexpr duration one_way = milliseconds(10);
  h3_twin host(1, sim::link_config{.latency = one_way});
  // A window under waterfall.js's size: its response's rest and FIN wait for the client's
  // MAX_DATA, a round trip after its handler answered; "/" fits at once.
  host.client.max_data = 2048;
  REQUIRE(hello_web::waterfall_js.size() > host.client.max_data);
  const auto got = host.fetch_all({get("/"), get("/waterfall.js")});
  REQUIRE(got.size() == 2);
  CHECK_EQ(got[0].status, 200u);
  CHECK_EQ(got[1].status, 200u);
  CHECK_EQ(got[1].response_body.size(), hello_web::waterfall_js.size());
  (void)host.sim.run_until([] { return false; }, seconds(1)); // the client's close arrives
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(host.env.log);
  const auto find = [&](log::kind what, std::string_view prefix) -> const hello_twin::logged_op* {
    for (const hello_twin::logged_op& op : ops)
      if (op.what == what && op.line.starts_with(prefix))
        return &op;
    return nullptr;
  };
  const auto* conn = find(log::kind::start, "I net > QUIC client 10.0.0.4");
  const auto* shake = find(log::kind::start, "I tls > QUIC handshake from 10.0.0.4");
  const auto* small = find(log::kind::start, "I http > 10.0.0.4 GET / HTTP/3");
  const auto* script = find(log::kind::start, "I http > 10.0.0.4 GET /waterfall.js HTTP/3");
  REQUIRE(conn != nullptr);
  REQUIRE(shake != nullptr);
  REQUIRE(small != nullptr);
  REQUIRE(script != nullptr);
  CHECK_EQ(conn->parent, 0u);
  CHECK_EQ(shake->parent, conn->id);
  CHECK_EQ(small->parent, conn->id);
  CHECK_EQ(script->parent, conn->id);
  const auto* small_end = find(log::kind::done, "I http 10.0.0.4 GET / HTTP/3 200");
  const auto* script_end = find(log::kind::done, "I http 10.0.0.4 GET /waterfall.js HTTP/3 200");
  REQUIRE(small_end != nullptr);
  REQUIRE(script_end != nullptr);
  // "/"'s FIN went in the turn that answered it, before any reply could come back; the
  // script's a round trip after its answer: its end waited for it.
  CHECK(small_end->elapsed < one_way + one_way);
  CHECK(script_end->elapsed >= small_end->elapsed + one_way + one_way);
  const auto* closed = find(log::kind::done, "I net closed after 2 requests");
  REQUIRE(closed != nullptr);
  CHECK_EQ(closed->id, conn->id);
}

TEST_CASE("hello-web h3 twin: each QUIC connection counts its own requests, the slot of an "
          "earlier one taken by a later one") {
  h3_twin host;
  REQUIRE(host.fetch_all({get("/"), get("/items/1")}).size() == 2);
  (void)host.sim.run_until([] { return false; }, seconds(2)); // its slot is free again
  REQUIRE(host.fetch_all({get("/")}).size() == 1);
  (void)host.sim.run_until([] { return false; }, seconds(2));
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(host.env.log);
  std::vector<std::uint32_t> conns;
  std::vector<std::string> ends;
  for (const hello_twin::logged_op& op : ops)
    if (op.what == log::kind::start && op.line.starts_with("I net > QUIC client 10.0.0.4"))
      conns.push_back(op.id);
  REQUIRE(conns.size() == 2);
  for (const std::uint32_t id : conns)
    for (const hello_twin::logged_op& op : ops)
      if (op.what == log::kind::done && op.id == id)
        ends.push_back(op.line.substr(0, op.line.rfind(' ', op.line.rfind(' ') - 1)));
  REQUIRE(ends.size() == 2);
  CHECK_EQ(ends[0], "I net closed after 2 requests"sv);
  CHECK_EQ(ends[1], "I net closed after 1 request"sv);
}

TEST_CASE("hello-web h3 twin: an HTTP/3 handshake the client refuses ends with the client's "
          "alert") {
  h3_twin host;
  host.client.auth.pin = "sha256//not-the-host's";
  const auto got = host.fetch_all({get("/")});
  CHECK(host.client.auth.refused != 0);
  const std::vector<std::string> lines = host.logged();
  CHECK_EQ(count_of(lines, "I tls > QUIC handshake from 10.0.0.4"), std::size_t{1});
  // bad_certificate (RFC 8446 6): the client's CONNECTION_CLOSE, CRYPTO_ERROR 0x12a.
  CHECK_EQ(count_of(lines, "W tls handshake failed: the client's alert 42 "), std::size_t{1});
  CHECK_EQ(count_of(lines, "I tls handshake, ALPN h3"), std::size_t{0});
}

TEST_CASE("hello-web h3 twin: a live-log stream over HTTP/2 on TCP 443 is logged when it ends, "
          "from the client's address") {
  h3_twin host;
  using tls_side_type = hello_tls::client_tls<pinned, web_host::uptime_clock<exec::executor>>;
  tls_side_type tls_side(host.sim.ex, pinned{});
  tls_side.auth.pin = std::string(host.env.identity->pin());
  hello_tls::h2_seen seen;
  // GET /log, then the connection closed at once: its end stops the stream's handler.
  REQUIRE(host.sim.run(hello_tls::h2_frames(host.sim.hosts[2]->net, tls_side,
                                            io::ipv4_endpoint{addr(2), 443},
                                            {{"vtr.local", "/log"}}, {}, 0, &seen),
                       seconds(120)));
  REQUIRE(seen.h2);
  REQUIRE(host.sim.run_until([&] { return host.env.live_log->streams() == 0; }, seconds(120)));
  std::vector<std::string> lines;
  for (std::string& line : host.logged())
    if (line.find(" GET /log ") != std::string::npos)
      lines.push_back(std::move(line));
  REQUIRE(lines.size() == 2u); // the request's start, then its end
  CHECK_EQ(lines[0], "I http > 10.0.0.4 GET /log HTTP/2");
  CHECK(lines[1].starts_with("I http 10.0.0.4 GET /log HTTP/2 "));
}

TEST_CASE("hello-web h3 twin: an HTTP/2 connection on TCP 443 is told of HTTP/3 by one ALTSVC "
          "frame on stream 0, for its first request's origin") {
  h3_twin host;
  using tls_side_type = hello_tls::client_tls<pinned, web_host::uptime_clock<exec::executor>>;
  tls_side_type tls_side(host.sim.ex, pinned{});
  tls_side.auth.pin = std::string(host.env.identity->pin());
  hello_tls::h2_seen seen;
  REQUIRE(host.sim.run(
      hello_tls::h2_frames(host.sim.hosts[2]->net, tls_side, io::ipv4_endpoint{addr(2), 443},
                           {{"VTR.local:443"}, {"vtr.local", "/items/2"}}, {}, 2, &seen),
      seconds(120)));
  REQUIRE(seen.h2);
  const auto frames = seen.payloads(http2::frame_type::altsvc, 0);
  REQUIRE(frames.size() == 1u);
  CHECK_EQ(hello_tls::altsvc_text(frames[0]), R"(https://vtr.local|h3=":443"; ma=86400)"sv);
  CHECK(seen.first(http2::frame_type::altsvc, 0) < seen.first(http2::frame_type::headers, 1));
  // Only on stream 0, and both requests answered.
  std::size_t altsvc = 0;
  for (const auto& f : seen.frames)
    altsvc += f.type == http2::frame_type::altsvc ? 1 : 0;
  CHECK_EQ(altsvc, 1u);
  CHECK_EQ(seen.payloads(http2::frame_type::headers, 3).size(), 1u);
  CHECK_EQ(host.env.h2->responses, 2u);
}

TEST_CASE("hello-web h3 twin: an HTTP/2 response its client's window holds back on TCP 443 "
          "tells what it waits for, through the Alt-Svc handler") {
  // The client's stream window is 8 bytes and it returns none: /'s 16 bytes wait for the
  // stream's window until the server resets it. The handler HTTP/2 calls on TCP 443 is the
  // one that sends ALTSVC (alt_svc.hpp's) over web::metrics' counter (request_counts.hpp),
  // each of which passes the wait on.
  h3_twin host;
  using tls_side_type = hello_tls::client_tls<pinned, web_host::uptime_clock<exec::executor>>;
  tls_side_type tls_side(host.sim.ex, pinned{});
  tls_side.auth.pin = std::string(host.env.identity->pin());
  hello_tls::h2_seen seen;
  REQUIRE(host.sim.run(hello_tls::h2_frames(host.sim.hosts[2]->net, tls_side,
                                            io::ipv4_endpoint{addr(2), 443}, {{"vtr.local", "/"}},
                                            {}, 1, &seen, 8),
                       seconds(120)));
  REQUIRE(seen.h2);
  REQUIRE(seen.first(http2::frame_type::rst_stream, 1) < seen.frames.size());
  std::vector<std::string> waits;
  for (std::string& line : host.logged())
    if (line.starts_with("I http = "))
      waits.push_back(std::move(line));
  CHECK_EQ(waits.size(), 1u);
  REQUIRE(!waits.empty());
  CHECK_EQ(waits[0], "I http = stream's window, 30.0 s left"); // the host's write_timeout
}

TEST_CASE("hello-web h3 twin: an HTTP/2 response its client's window holds back on TCP 443 "
          "and then reopens tells its wait's end, through the Alt-Svc handler") {
  // As above, but the client returns 4 KiB to the stream once it has spent its 8 bytes: the
  // wait's end passes through the same two handlers, and the response ends unreset.
  h3_twin host;
  using tls_side_type = hello_tls::client_tls<pinned, web_host::uptime_clock<exec::executor>>;
  tls_side_type tls_side(host.sim.ex, pinned{});
  tls_side.auth.pin = std::string(host.env.identity->pin());
  hello_tls::h2_seen seen;
  REQUIRE(host.sim.run(hello_tls::h2_frames(host.sim.hosts[2]->net, tls_side,
                                            io::ipv4_endpoint{addr(2), 443}, {{"vtr.local", "/"}},
                                            {}, 1, &seen, 8, 4096),
                       seconds(120)));
  REQUIRE(seen.h2);
  CHECK(seen.first(http2::frame_type::rst_stream, 1) == seen.frames.size()); // never reset
  std::vector<std::string> waits;
  for (std::string& line : host.logged())
    if (line.starts_with("I http = "))
      waits.push_back(std::move(line));
  CHECK(waits ==
        (std::vector<std::string>{"I http = stream's window, 30.0 s left", "I http = resumed"}));
}

TEST_CASE("hello-web h3 twin: with web::ipv6 one dual-stack socket answers HTTP/3 at the SLAAC "
          "address") {
  h3_twin host;
  const io::ipv6_address slaac = host.advertise();
  const auto got = host.fetch_all_to(io::ipv6_endpoint{slaac, 443}, {get("/"), get("/items/2")});
  REQUIRE(got.size() == 2);
  CHECK_EQ(got[0].status, 200u);
  CHECK_EQ(got[0].response_body, "Hello from vtr!\n"sv);
  CHECK_EQ(got[1].status, 200u);
  CHECK_EQ(got[1].response_body, R"({"id":2,"name":"ship"})"sv);
  // And at the IPv4 address on the same socket, after it.
  const auto over4 = host.fetch_all({get("/")});
  REQUIRE(over4.size() == 1);
  CHECK_EQ(over4[0].status, 200u);
  CHECK_EQ(host.env.h3->connections, 2u);
  CHECK_EQ(host.env.h3->responses, 3u);
}

TEST_CASE("hello-web h3 twin: an IPv6 TCP connection is told of HTTP/3 by Alt-Svc on both "
          "ports") {
  h3_twin host;
  const io::ipv6_address slaac = host.advertise();
  fixed_buffer_pool<4096, 8> pool;
  hello_tls::reply plain;
  REQUIRE(host.sim.run(
      get_plain(host.sim.hosts[2]->net, pool, io::ipv6_endpoint{slaac, 80}, "/", &plain),
      seconds(120)));
  CHECK_EQ(plain.code, 200);
  CHECK(plain.head.find("\r\nAlt-Svc: h3=\":443\"; ma=86400, h2=\":443\"; ma=86400\r\n") !=
        std::string::npos);
  using tls_side_type = hello_tls::client_tls<pinned, web_host::uptime_clock<exec::executor>>;
  tls_side_type tls_side(host.sim.ex, pinned{});
  tls_side.auth.pin = std::string(host.env.identity->pin());
  hello_tls::reply secure;
  REQUIRE(host.sim.run(hello_tls::get_secure(host.sim.hosts[2]->net, pool, tls_side,
                                             io::ipv6_endpoint{slaac, 443}, "/", &secure),
                       seconds(120)));
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  CHECK(secure.head.find("\r\nAlt-Svc: h3=\":443\"; ma=86400\r\n") != std::string::npos);
  // The answer HTTP/3 then gives at that address.
  const auto got = host.fetch_all_to(io::ipv6_endpoint{slaac, 443}, {get("/")});
  REQUIRE(got.size() == 1);
  CHECK_EQ(got[0].status, 200u);
}

TEST_CASE("hello-web h3 twin: a POST past the stream's credit is pulled as it arrives, one past "
          "max_body is 413") {
  h3_twin host;
  // JSON whitespace pads the item past the QUIC stream's window (h3_storage's ring, 8192),
  // which the client can only fill as the route's reads extend its credit.
  exchange posted = get("/items");
  posted.method = "POST";
  posted.fields = {{"content-type", "application/json"}};
  posted.body = R"({"name":"rope")" + std::string(20000, ' ') + "}";
  REQUIRE(posted.body.size() > 2 * 8192);
  exchange too_large = posted;
  too_large.body = R"({"name":"rope")" + std::string(70000, ' ') + "}";
  REQUIRE(too_large.body.size() > http::limits{}.max_body);
  const auto got = host.fetch_all({posted});
  REQUIRE(got.size() == 1);
  CHECK_EQ(got[0].status, 201u);
  CHECK_EQ(got[0].response_body, R"({"id":3,"name":"rope"})"sv);
  const auto refused = host.fetch_all({too_large});
  CHECK_EQ(refused[0].status, 413u);
  CHECK_EQ(host.env.h3->oversized_bodies, 1u);
  CHECK_EQ(host.env.h3->requests, 2u);
}

TEST_CASE("hello-web h3 twin: the awaited, pulling and streaming routes run over HTTP/3") {
  h3_twin host;
  exchange posted = get("/items");
  posted.method = "POST";
  posted.body = R"({"name":"rope"})";
  posted.fields = {{"content-type", "application/json"}};
  const auto got = host.fetch_all({posted, get("/fail")});
  REQUIRE(got.size() == 2);
  CHECK_EQ(got[0].status, 201u); // the pulling route read the body
  CHECK_EQ(got[0].response_body, R"({"id":3,"name":"rope"})"sv);
  CHECK_EQ(got[1].status, 500u); // the coroutine route threw: the error page
  const auto read_back = host.fetch_all({get("/items/3")});
  CHECK_EQ(read_back[0].response_body, R"({"id":3,"name":"rope"})"sv);
  CHECK_EQ(host.env.h3->handler_failures, 1u);
  // The event stream: its head and a first event arrive while it runs; the client's close
  // ends its task.
  http3::testing::client app;
  app.close_when_done = false;
  app.requests.push_back(get("/log"));
  fetched seen;
  io::cancel_source stop_client;
  host.sim.ex.spawn(fetch(host.sim.hosts[2]->net, host.sim.ex, host.client, app,
                          io::ipv4_endpoint{addr(2), 443}, stop_client.token(), &seen));
  REQUIRE(host.sim.run_until([&] { return app.requests[0].received > 0; }, seconds(30)));
  CHECK(!app.requests[0].done); // it streams
  stop_client.request_cancel();
  REQUIRE(host.sim.run_until([&] { return seen.ended; }, seconds(30)));
  CHECK(host.sim.run_until([&] { return host.env.h3->running_peak >= 1; }, seconds(1)));
  // The client went without a CONNECTION_CLOSE: the server's idle timeout ends the
  // connection and stops the stream (no other connection turns meanwhile). The request is
  // logged then, from the client's address, not the unspecified one.
  REQUIRE(host.sim.run_until([&] { return host.env.live_log->streams() == 0; }, seconds(120)));
  std::vector<std::string> lines;
  for (std::string& line : host.logged())
    if (line.find(" GET /log ") != std::string::npos)
      lines.push_back(std::move(line));
  REQUIRE(lines.size() == 2u); // the request's start, then its end
  CHECK_EQ(lines[0], "I http > 10.0.0.4 GET /log HTTP/3");
  CHECK(lines[1].starts_with("I http 10.0.0.4 GET /log HTTP/3 200 "));
}

namespace {

// A heap that refuses every take (the arena memory's hooks).
void* refuse(void*, std::size_t, std::size_t) noexcept { return nullptr; }

// The arenas' own take, while `refuse_at_start` stands in for it.
void* (*arena_take)(void*, std::size_t, std::size_t) noexcept = nullptr;
void refuse_at_start(alloc::arena_memory& memory) noexcept {
  arena_take = memory.take;
  memory.take = refuse;
}

} // namespace

TEST_CASE("hello-web h3 twin: with HTTP/3's slots refused at start, no port announces it") {
  h3_twin host(1, {}, refuse_at_start);
  // Every part has started (HTTP/3's slots refused): the heap is back for the requests.
  host.env.arenas->take = arena_take;
  const auto plain = host.request("/");
  CHECK_EQ(plain.code, 200);
  CHECK(plain.head.find("Alt-Svc") == std::string::npos);
  using tls_side_type = hello_tls::client_tls<pinned, web_host::uptime_clock<exec::executor>>;
  tls_side_type tls_side(host.sim.ex, pinned{});
  tls_side.auth.pin = std::string(host.env.identity->pin());
  hello_tls::reply secure;
  fixed_buffer_pool<4096, 8> pool;
  REQUIRE(host.sim.run(hello_tls::get_secure(host.sim.hosts[2]->net, pool, tls_side,
                                             io::ipv4_endpoint{addr(2), 443}, "/", &secure),
                       seconds(120)));
  CHECK_EQ(secure.code, 200);
  CHECK(secure.head.find("Alt-Svc") == std::string::npos);
  hello_tls::h2_seen over_h2;
  REQUIRE(host.sim.run(hello_tls::h2_frames(host.sim.hosts[2]->net, tls_side,
                                            io::ipv4_endpoint{addr(2), 443}, {{}}, {}, 1, &over_h2),
                       seconds(120)));
  REQUIRE(over_h2.h2);
  CHECK_EQ(over_h2.payloads(http2::frame_type::headers, 1).size(), 1u);
  CHECK(over_h2.payloads(http2::frame_type::altsvc, 0).empty());
  const auto none = host.fetch_all({get("/")}, seconds(120));
  CHECK(!none[0].done);
  CHECK_EQ(host.env.h3->connections, 0u);
}
TEST_CASE("hello-web h3 twin: pages over a lossy, reordering link, three fixed seeds") {
  for (std::uint64_t seed : {3u, 7u, 11u}) {
    h3_twin host(
        seed,
        {.latency = milliseconds(2), .jitter = milliseconds(2), .loss = 0.05, .duplicate = 0.02});
    const auto got = host.fetch_all({get("/"), get("/items/2"), get("/metrics")}, seconds(120));
    REQUIRE(got.size() == 3);
    CHECK_EQ(got[0].response_body, "Hello from vtr!\n"sv);
    CHECK_EQ(got[1].response_body, R"({"id":2,"name":"ship"})"sv);
    CHECK_EQ(got[2].status, 200u);
  }
}

TEST_CASE("hello-web h3 twin: a connection whose state the heap refuses is closed at once") {
  h3_twin host;
  const auto first = host.fetch_all({get("/")});
  REQUIRE(first[0].status == 200u);
  auto* const take = host.env.arenas->take;
  host.env.arenas->take = refuse;
  const instant asked = host.sim.ex.now();
  const auto refused = host.fetch_all({get("/")}, seconds(20));
  CHECK(!refused[0].done || refused[0].status != 200u);
  CHECK(host.sim.ex.now() - asked < seconds(5)); // closed, not waited out
  CHECK_EQ(host.env.h3->refused_connections, 1u);
  host.env.arenas->take = take;
  const auto again = host.fetch_all({get("/")});
  CHECK_EQ(again[0].status, 200u);
}
