// hello-web's twin on HTTPS: hello.cpp (web::https{} and web::h2{}, /cert) on the simulated
// web host over the native stack, with a scripted DNS server and simulated NTP servers for
// /now (ntp_servers.hpp), and clients of HTTP, HTTP/1.1 over TLS and HTTP/2 over TLS (ALPN)
// on one segment with fixed seeds. The certificate is the one the host made at start: the
// TLS clients accept it by its key's pin (the host's identity, which /cert also serves), as
// `curl --pinnedpubkey` does, and the tests read its names. Host 1 serves DNS, 2 the
// application, 4 is the client, 3 another mDNS responder in the conflict case, 10 to 13 the
// NTP servers; with a router (ipv6_link.hpp) the application's SLAAC address is on the leaf
// too.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/room.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web_host/self_signed.hpp>
#include <vtr/x509/certificate.hpp>

#include <vtr/web_host/ntp_service.hpp>

#include "../../web-app/test_credentials.hpp"
#include "ipv6_link.hpp"
#include "logged.hpp"
#include "now_json.hpp"
#include "ntp_servers.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

// What the client saw: the status code (0: no response), the head, the body, and for
// HTTPS whether the handshake completed and the protocol ALPN chose.
struct reply {
  int code = 0;
  std::string head;
  std::string body;
  bool handshake = false;
  std::string alpn;
};

// The response's status, head and body from its whole text.
void parse_reply(const std::string& text, reply* out) {
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 "))
    return;
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->head = text.substr(0, blank == std::string::npos ? text.size() : blank + 2);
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

// Accepts the server's leaf by its key's pin (`sha256//` and the base64 of the SHA-256 of
// its SubjectPublicKeyInfo, curl's --pinnedpubkey), whatever its names: the host's
// self-signed certificate is trusted by its key alone.
// With `checks_name` it also refuses a leaf that does not cover the name it asked for (the
// server_name), as a browser does.
struct pinned_authenticator {
  static constexpr std::size_t max_chain = 1;
  std::string pin; // the pin wanted
  bool checks_name = false;
  unsigned accepted = 0, refused = 0;
  tls::result<x509::public_key_view>
  authenticate(tls::certificate_chain chain, std::string_view host, std::int64_t /*now*/) noexcept {
    if (chain.empty() || (checks_name && !web_host::leaf_covers(chain, host))) {
      ++refused;
      return std::unexpected(tls::alert::bad_certificate);
    }
    const auto leaf = x509::parse(chain[0]);
    if (!leaf || leaf->key.algorithm != x509::key_algorithm::ec_p256) {
      ++refused;
      return std::unexpected(tls::alert::bad_certificate);
    }
    std::array<char, web_host::self_signed::pin_text_size> text{};
    web_host::write_pin(crypto::sha256::hash(leaf->key.spki), text);
    if (std::string_view(text.data(), text.size()) != pin) {
      ++refused;
      return std::unexpected(tls::alert::bad_certificate);
    }
    ++accepted;
    return leaf->key;
  }
};
using client_config = tls::client_config<provider, pinned_authenticator>;

constexpr std::string_view alpn_h2[] = {"h2"};
constexpr std::string_view alpn_h3[] = {"h3"};

// The client's TLS: a DRBG from a fixed seed, the pin, no ALPN unless a test sets one.
struct client_tls {
  explicit client_tls(exec::executor& ex) : entropy(0x636c74), clock{&ex} {}
  random::seeded_source entropy;
  crypto::hmac_drbg drbg =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  web_host::uptime_clock<exec::executor> clock;
  pinned_authenticator auth;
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

using conn_type = tls::client<provider, pinned_authenticator>;

// A TCP connection to `to`, over IPv4 or IPv6, and the stream TLS runs over.
auto connect_to(net::stack& client, io::ipv4_endpoint to) {
  return net::legacy::tcp_connect(client, to, {});
}
auto connect_to(net::stack& client, io::ipv6_endpoint to) {
  return net::legacy::tcp6_connect(client, to, {});
}
template <class Endpoint>
using stream_to = std::conditional_t<std::is_same_v<Endpoint, io::ipv6_endpoint>, net::tcp6_stream,
                                     net::tcp_stream>;

// The handshake, a failure counted as not completed.
template <class State>
task<bool> handshake(State& state) {
  bool shaken = false;
  try {
    shaken = co_await state.handshake({});
  } catch (const vtr::failure&) {
    shaken = false;
  }
  co_return shaken;
}

// GET `path` over HTTPS on `to` as HTTP/1.1: the handshake, the request, the response read
// to the server's close.
template <class Endpoint>
task<void> get_secure(net::stack& client, buffer_pool& pool, client_tls& tls_side, Endpoint to,
                      std::string path, reply* out) {
  auto s = co_await connect_to(client, to);
  if (!s)
    co_return;
  conn_type conn(tls_side.cfg, tls_side.storage);
  tls::stream_state<conn_type, stream_to<Endpoint>> state(
      conn, std::move(*s),
      tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
  out->handshake = co_await handshake(state);
  out->alpn = std::string(conn.alpn());
  if (out->handshake) {
    io::legacy_stream<decltype(state.handle())> hs(state.handle());
    auto sent =
        co_await hs.write(request_of(pool, path), io::cancel_token{}, io::write_option::flush);
    if (sent.status) {
      std::string text;
      co_await read_all(hs, pool, &text);
      parse_reply(text, out);
    }
  }
  state.close();
  co_await state.quiesce();
}

// GETs `paths` over HTTPS on `to` as HTTP/2 (ALPN "h2"), one stream each on one
// connection: their replies in `out` (in order), `alpn` what the server chose. A path with
// a non-empty entry in `posted` (when given) is POSTed that body as application/json.
template <class Endpoint>
task<void> get_h2(net::stack& client, buffer_pool& pool, exec::executor& ex, client_tls& tls_side,
                  Endpoint to, std::vector<std::string> paths, std::vector<reply>* out,
                  std::string* alpn, std::vector<std::string> posted = {}) {
  static constexpr http::field json_type[] = {{"content-type", "application/json"}};
  out->assign(paths.size(), reply{});
  auto s = co_await connect_to(client, to);
  if (!s)
    co_return;
  tls_side.cfg.alpn = alpn_h2;
  conn_type conn(tls_side.cfg, tls_side.storage);
  tls::stream_state<conn_type, stream_to<Endpoint>> state(
      conn, std::move(*s),
      tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
  const bool shaken = co_await handshake(state);
  *alpn = std::string(conn.alpn());
  if (shaken && conn.alpn() == "h2") {
    io::legacy_stream<decltype(state.handle())> hs(state.handle());
    http2::client_config ccfg;
    http2::client_stats cstats;
    http2::client<decltype(hs), exec::executor> c(hs, ex, pool, ccfg, cstats);
    std::vector<http2::client_request> rq;
    for (std::size_t i = 0; i < paths.size(); ++i) {
      rq.push_back({.scheme = "https", .authority = "vtr.local", .path = paths[i]});
      if (i < posted.size() && !posted[i].empty()) {
        rq.back().method = "POST";
        rq.back().fields = json_type;
        rq.back().body = std::as_bytes(std::span(posted[i].data(), posted[i].size()));
      }
    }
    std::vector<std::array<std::byte, 1024>> bodies(paths.size());
    // Each response's fields in an arena over a room of its own, drawing on nothing past it.
    std::vector<alloc::testing::room_for<1024>> rooms(paths.size());
    std::deque<alloc::arena> arenas; // never moved: the responses point at them
    std::vector<http2::client_response> rs(paths.size());
    for (std::size_t i = 0; i < paths.size(); ++i) {
      arenas.emplace_back(rooms[i].bytes);
      rs[i].body_storage = bodies[i];
      rs[i].arena = &arenas[i];
    }
    (void)co_await c.exchange(rq, rs);
    for (std::size_t i = 0; i < paths.size(); ++i) {
      (*out)[i].handshake = true;
      (*out)[i].alpn = "h2";
      (*out)[i].code = rs[i].status;
      (*out)[i].body.assign(reinterpret_cast<const char*>(bodies[i].data()), rs[i].body_size);
    }
    co_await c.close();
  }
  state.close();
  co_await state.quiesce();
}

// Another host's mDNS responder on the segment, answering for `name` on `st` (host 3) from
// its own socket on port 5353, so the application's responder, probing after it has
// announced, finds the name taken and takes `name`-2 (RFC 6762 9). `pool` must outlive the
// stack (the stacks hold its buffers until they go).
struct rival_responder {
  using responder_type = vtr::mdns::responder<net::legacy::udp_socket, exec::executor>;
  rival_responder(net::stack& st, exec::executor& ex, buffer_pool& pool, const char* name,
                  io::cancel_token stop) {
    auto bound = net::legacy::udp_bind(st, vtr::mdns::port);
    REQUIRE(bound.has_value());
    socket.emplace(std::move(*bound));
    REQUIRE(st.join_group(vtr::mdns::group));
    vtr::mdns::config c{.seed = random::key{0x726976616c, 3}};
    c.hostname = name;
    c.on_link = &net::interface_on_link;
    responder.emplace(*socket, ex, pool, &net::interface_address, &st, c);
    ex.spawn(responder->run(stop));
  }
  std::optional<net::legacy::udp_socket> socket;
  std::optional<responder_type> responder; // after the socket it reads
};

using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;

// Resolves `name`'s A record (the resolver asks the application's responder, port 5353).
task<void> lookup(resolver_type& resolver, const char* name, dns::result* out) {
  *out = co_await resolver.resolve(name, 1);
}

// The dNSName entries of the certificate `der`.
std::vector<std::string> dns_names_of(std::span<const std::byte> der) {
  std::vector<std::string> out;
  const auto leaf = x509::parse(der);
  if (!leaf)
    return out;
  x509::for_each_name(leaf->san, [&](const x509::general_name& n) {
    if (n.type == x509::name_type::dns_name)
      out.emplace_back(reinterpret_cast<const char*>(n.value.data()), n.value.size());
    return true;
  });
  return out;
}

struct twin {
  // `advertises`: a router on the segment advertises the twin's prefix for SLAAC
  // (ipv6_link.hpp), so the application takes an IPv6 address beside its IPv4 one.
  // `rival_name`: host 3 answers for that mDNS name, announced before the application starts.
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {}, bool advertises = false,
                const char* rival_name = nullptr)
      : env(random::key{seed, 2}), sim(seed, link) {
    for (std::uint8_t host = 1; host <= 4; ++host)
      sim.add_host(host);
    if (rival_name != nullptr) {
      rival.emplace(sim.hosts[2]->net, sim.ex, rival_pool, rival_name, stop.token());
      REQUIRE(sim.run_until(
          [&] { return rival->responder->current() == vtr::mdns::state::serving; }, seconds(10)));
    }
    if (advertises) {
      router.emplace(sim.seg);
      sim.ex.spawn(router->run(sim.ex, stop.token()));
    }
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    servers.emplace(sim, script, 10,
                    std::initializer_list<hello_twin::ntp_role>{
                        hello_twin::ntp_role::answer, hello_twin::ntp_role::answer,
                        hello_twin::ntp_role::answer, hello_twin::ntp_role::answer},
                    stop.token());
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
    if (env.identity != nullptr)
      tls_side->auth.pin = std::string(env.identity->pin());
  }
  ~twin() {
    stop.request_cancel();
    // Every task (the servers, their connections, the NTP service, the DNS and NTP
    // servers) ends before the pools their leases come from.
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply request(std::string path) {
    reply out;
    REQUIRE(sim.run(get(sim.hosts[3]->net, client_pool, std::move(path), &out), seconds(120)));
    return out;
  }
  // GET `path` over HTTPS/1.1 from the client to `to` (the application's IPv4 address by
  // default).
  template <class Endpoint = io::ipv4_endpoint>
  reply request_secure(std::string path, Endpoint to = io::ipv4_endpoint{addr(2), 443}) {
    reply out;
    REQUIRE(
        sim.run(get_secure(sim.hosts[3]->net, client_pool, *tls_side, to, std::move(path), &out),
                seconds(120)));
    return out;
  }
  // GET `paths` over HTTPS/2 on one connection to `to` (POST those with a body in `bodies`).
  template <class Endpoint = io::ipv4_endpoint>
  std::vector<reply> request_h2(std::vector<std::string> paths, std::string* alpn = nullptr,
                                Endpoint to = io::ipv4_endpoint{addr(2), 443},
                                std::vector<std::string> bodies = {}) {
    std::vector<reply> out;
    std::string chosen;
    REQUIRE(sim.run(get_h2(sim.hosts[3]->net, h2_pool, sim.ex, *tls_side, to, std::move(paths),
                           &out, &chosen, std::move(bodies)),
                    seconds(120)));
    if (alpn != nullptr)
      *alpn = chosen;
    return out;
  }
  // `name`'s A record, asked of the application's responder by the client (host 4).
  dns::result resolve(const char* name) {
    if (!resolver) {
      sockets.emplace(net::udp_socket_source{&sim.hosts[3]->net});
      resolver.emplace(*sockets, sim.ex, resolver_pool, dns::config{.seed = random::key{7, 9}});
      const io::ipv4_endpoint responder{addr(2), vtr::mdns::port};
      resolver->set_servers(std::span(&responder, 1));
    }
    dns::result out;
    REQUIRE(sim.run(lookup(*resolver, name, &out), seconds(60)));
    return out;
  }
  // The event log's lines so far that start with `prefix` (the drain given a millisecond
  // to run), each "LEVEL CATEGORY MESSAGE".
  std::vector<std::string> logged(std::string_view prefix) {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    std::vector<std::string> out;
    for (std::string& line : hello_twin::logged_lines(env.log))
      if (line.starts_with(prefix))
        out.push_back(std::move(line));
    return out;
  }

  // The pools and the environment (which owns the application's pools) before the
  // network: its stacks hold buffers until they are destroyed.
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<4096, 32> client_pool;
  fixed_buffer_pool<16384 + 9, 4> h2_pool; // the HTTP/2 client's frame buffers
  fixed_buffer_pool<2048, 8> rival_pool;
  fixed_buffer_pool<2048, 8> resolver_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim; // IPv6 on every host (hello.cpp passes web::ipv6)
  std::optional<hello_twin::ipv6_router> router;
  std::optional<rival_responder> rival;
  std::optional<net::legacy::udp_socket_source> sockets;
  std::optional<resolver_type> resolver; // after the sockets it opens from
  std::optional<client_tls> tls_side{std::in_place, sim.ex};
  std::optional<net::udp_socket> dns_socket;
  dns::testing::server_script script;
  io::cancel_source stop;
  std::optional<hello_twin::basic_ntp_servers<hello_twin::twin_network>> servers;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web https twin: one table answers on HTTP, HTTPS/1.1 and HTTPS/2 alike") {
  twin host;
  REQUIRE(host.started == 0);
  REQUIRE(host.env.https != nullptr);
  REQUIRE(host.env.identity != nullptr);
  const auto plain = host.request("/");
  CHECK_EQ(plain.code, 200);
  CHECK_EQ(plain.body, "Hello from vtr!\n"sv);
  const auto secure = host.request_secure("/");
  CHECK(secure.handshake);
  CHECK_EQ(secure.alpn, ""sv); // the client offered none: HTTP/1.1
  CHECK_EQ(secure.code, 200);
  CHECK_EQ(secure.body, "Hello from vtr!\n"sv);
  const auto item = host.request_secure("/items/2");
  CHECK_EQ(item.code, 200);
  CHECK_EQ(item.body, R"({"id":2,"name":"ship"})"sv);
  CHECK_EQ(host.request_secure("/items/7").code, 404);
  CHECK_EQ(host.request("/items/7").code, 404);
  std::string alpn;
  const auto h2 = host.request_h2({"/", "/items/2", "/items/7", "/nowhere"}, &alpn);
  CHECK_EQ(alpn, "h2"sv);
  REQUIRE(h2.size() == 4);
  CHECK_EQ(h2[0].code, 200);
  CHECK_EQ(h2[0].body, "Hello from vtr!\n"sv);
  CHECK_EQ(h2[1].code, 200);
  CHECK_EQ(h2[1].body, R"({"id":2,"name":"ship"})"sv);
  CHECK_EQ(h2[2].code, 404);
  CHECK_EQ(h2[3].code, 404);
  // What the HTTP/2 connection held at most of the host's connection pool (four streams,
  // no bodies): its input and output buffers, whatever their size against a frame's.
  REQUIRE(host.env.h2 != nullptr);
  CHECK_EQ(host.env.h2->buffers_peak, 2u);
  CHECK_EQ(host.env.h2->no_buffer, 0u);
  // One router behind both ports and both versions: its refusals count all of them.
  CHECK_EQ(host.env.router->not_found, 1u);
  CHECK_EQ(host.env.server->requests, 5u); // HTTP/1.1's, over either scheme
  CHECK_EQ(host.env.https->handshakes, 4u);
  CHECK_EQ(host.env.https->handshake_failures, 0u);
  CHECK_EQ(host.tls_side->auth.accepted, 4u);
  // Each scheme was admitted under the one budget.
  CHECK_EQ(host.env.https_budget->peak[0], 1u);
  CHECK_EQ(host.env.https_budget->peak[1], 1u);
  // /metrics' requests by version and status class: the five HTTP/1.1 answers over either
  // scheme (three 200s, two 404s) and the four HTTP/2 ones (two of each).
  const auto doc = host.request("/metrics");
  CHECK_EQ(doc.code, 200);
  CHECK(doc.body.find(R"("requests":{"http1":{"1xx":0,"2xx":3,"3xx":0,"4xx":2,"5xx":0},)"
                      R"("http2":{"1xx":0,"2xx":2,"3xx":0,"4xx":2,"5xx":0}})") !=
        std::string::npos);
}

TEST_CASE("hello-web https twin: an HTTP/2 POST body several times the connection buffer "
          "streams beside GETs on one connection") {
  twin host;
  REQUIRE(host.started == 0);
  const std::string big = "{\"name\":\"big\"" + std::string(60000 - 14, ' ') + "}";
  REQUIRE(big.size() == 60000u);
  const auto h2 =
      host.request_h2({"/items", "/items/1", "/items/2"}, nullptr, io::ipv4_endpoint{addr(2), 443},
                      std::vector<std::string>{big, "", ""});
  REQUIRE(h2.size() == 3);
  CHECK_EQ(h2[0].code, 201);
  CHECK_EQ(h2[0].body, R"({"id":3,"name":"big"})"sv);
  CHECK_EQ(h2[1].code, 200);
  CHECK_EQ(h2[2].code, 200);
  CHECK_EQ(host.request_h2({"/items/3"})[0].body, R"({"id":3,"name":"big"})"sv);
  CHECK_EQ(host.env.https->handshakes, 2u); // one connection for the three streams
  // The body held no more than the stream's buffers: in, out and body_buffers + 1.
  CHECK(host.env.h2->buffers_peak <= 7u);
  CHECK(host.env.h2->buffers_peak >= 3u);
}

TEST_CASE("hello-web https twin: the event log names each request's version, HTTP/2 on h2") {
  twin t;
  REQUIRE(t.started == 0);
  CHECK_EQ(t.request_secure("/items/2").code, 200);
  const auto h2 = t.request_h2({"/items/1", "/items/7"});
  REQUIRE(h2.size() == 2);
  CHECK_EQ(t.logged("I tls handshake, ALPN h2").size(), 1u);
  CHECK_EQ(t.logged("I http 10.0.0.4 GET /items/2 HTTP/1.1 200 ").size(), 1u);
  CHECK_EQ(t.logged("I http 10.0.0.4 GET /items/1 HTTP/2 200 ").size(), 1u);
  CHECK_EQ(t.logged("N http 10.0.0.4 GET /items/7 HTTP/2 404 ").size(), 1u);
  CHECK(t.logged("I http 10.0.0.4 GET /items/1 HTTP/1").empty()); // not also as HTTP/1.x
}

TEST_CASE("hello-web https twin: /now over HTTPS is 503 until the NTP clock is set, then its "
          "time with Date, over HTTP/1.1 and HTTP/2") {
  twin t;
  const auto early = t.request_secure("/now");
  CHECK_EQ(early.code, 503);
  CHECK(early.head.find("\r\nRetry-After: ") != std::string::npos);
  CHECK(early.head.find("\r\nDate: ") == std::string::npos);
  REQUIRE(t.sim.run_until([&] { return t.env.ntp->steps > 0; }, seconds(120)));
  const auto now = t.request_secure("/now");
  CHECK_EQ(now.code, 200);
  CHECK(now.body.starts_with(R"({"time":"2026-12-15T10:)"));
  CHECK_EQ(hello_twin::quality_of(now.body), "synchronized stratum 2");
  CHECK(now.head.find("\r\nDate: Tue, 15 Dec 2026 10:") != std::string::npos);
  const auto h2 = t.request_h2({"/now", "/"});
  REQUIRE(h2.size() == 2);
  CHECK_EQ(h2[0].code, 200);
  CHECK_EQ(hello_twin::quality_of(h2[0].body), "synchronized stratum 2");
  CHECK_EQ(h2[1].code, 200);
  CHECK_EQ(t.env.router->no_room, 0u);
}

TEST_CASE("hello-web https twin: the self-signed leaf names the host's address, and /cert its "
          "fingerprint and pin") {
  twin host;
  REQUIRE(host.env.identity != nullptr);
  const auto& identity = *host.env.identity;
  const auto leaf = x509::parse(identity.certificate());
  REQUIRE(leaf.has_value());
  CHECK(std::ranges::equal(leaf->subject, leaf->issuer));
  CHECK(leaf->has_san);
  bool names_address = false;
  std::vector<std::string> dns_names;
  x509::for_each_name(leaf->san, [&](const x509::general_name& n) {
    if (n.type == x509::name_type::ip_address && n.value.size() == 4) {
      const io::ipv4_address a = io::ipv4_address::from_octets(
          std::to_integer<std::uint8_t>(n.value[0]), std::to_integer<std::uint8_t>(n.value[1]),
          std::to_integer<std::uint8_t>(n.value[2]), std::to_integer<std::uint8_t>(n.value[3]));
      names_address = names_address || a == addr(2);
    }
    if (n.type == x509::name_type::dns_name)
      dns_names.emplace_back(reinterpret_cast<const char*>(n.value.data()), n.value.size());
    return true;
  });
  CHECK(names_address);
  // web::mdns("vtr"): the name the host answers for.
  CHECK_EQ(dns_names, std::vector<std::string>{"vtr.local"});
  // The fingerprint is the DER's SHA-256; the pin the key's.
  std::array<char, web_host::self_signed::fingerprint_text_size> fingerprint{};
  web_host::write_fingerprint(crypto::sha256::hash(identity.certificate()), fingerprint);
  CHECK_EQ(identity.fingerprint(), std::string_view(fingerprint.data(), fingerprint.size()));
  const std::string body = "sha256 " + std::string(identity.fingerprint()) + "\npin " +
                           std::string(identity.pin()) + "\n";
  const auto cert = host.request_secure("/cert");
  CHECK_EQ(cert.code, 200);
  CHECK_EQ(cert.body, body);
  CHECK_EQ(host.request("/cert").body, body);
}

TEST_CASE("hello-web https twin: after an mDNS conflict the leaf names vtr-2.local, which a "
          "client resolves and verifies") {
  // Host 3 answers for vtr.local first, so the application's responder takes vtr-2. The same
  // oracle runs on the UEFI and Linux hosts (tests/mdns_rival.py's check_renamed): change both.
  twin host(1, {}, false, "vtr");
  REQUIRE(host.started == 0);
  REQUIRE(host.env.identity != nullptr);
  REQUIRE(host.env.mdns != nullptr);
  REQUIRE(host.sim.run_until([&] { return host.env.mdns->announcements >= 1; }, seconds(20)));
  CHECK(host.env.mdns->conflicts >= 1u);
  // The client finds the application by its new name...
  const dns::result found = host.resolve("vtr-2.local");
  REQUIRE(found.code == dns::status::ok);
  REQUIRE(found.count == 1);
  CHECK(found.v4(0) == addr(2));
  // ...and asking for that name, accepts only a leaf that covers it.
  host.tls_side->auth.checks_name = true;
  host.tls_side->cfg.server_name = "vtr-2.local";
  const reply renamed = host.request_secure("/cert", io::ipv4_endpoint{found.v4(0), 443});
  CHECK(renamed.handshake);
  CHECK_EQ(renamed.code, 200);
  CHECK_EQ(host.tls_side->auth.accepted, 1u);
  CHECK_EQ(dns_names_of(host.env.identity->certificate()), std::vector<std::string>{"vtr-2.local"});
  // /cert serves the reissued leaf's fingerprint (the key, so the pin, stays).
  CHECK(renamed.body.starts_with("sha256 " + std::string(host.env.identity->fingerprint())));
  // The name the rival holds is no longer the leaf's.
  host.tls_side->cfg.server_name = "vtr.local";
  CHECK(!host.request_secure("/cert").handshake);
  CHECK_EQ(host.tls_side->auth.refused, 1u);
}

TEST_CASE("hello-web https twin: a self-signed leaf names IPv6 addresses after the IPv4 one, "
          "at most max_addresses, the unspecified skipped") {
  random::seeded_source entropy(7);
  web_host::self_signed identity(random::entropy_ref(entropy), "vtr");
  const io::ipv4_address v4 = addr(2);
  const std::array<io::ipv6_address, 5> v6 = {
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0x76, 0, 0, 0, 0, 2), io::ipv6_address{},
      io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 2),
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0x76, 0, 0, 0, 0, 3),
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0x76, 0, 0, 0, 0, 4)};
  identity.issue(std::span(&v4, 1), v6);
  CHECK_EQ(identity.issued(), 2u);
  const auto leaf = x509::parse(identity.certificate());
  REQUIRE(leaf.has_value());
  std::vector<std::vector<std::byte>> named;
  x509::for_each_name(leaf->san, [&](const x509::general_name& n) {
    if (n.type == x509::name_type::ip_address)
      named.emplace_back(n.value.begin(), n.value.end());
    return true;
  });
  // The IPv4 address, then the IPv6 ones in order, the unspecified skipped, four in all.
  REQUIRE(named.size() == web_host::self_signed::max_addresses);
  CHECK_EQ(named[0].size(), 4u);
  const std::array<std::size_t, 3> want = {0, 2, 3};
  for (std::size_t i = 0; i < want.size(); ++i) {
    REQUIRE(named[i + 1].size() == 16u);
    CHECK(std::memcmp(named[i + 1].data(), v6[want[i]].bytes.data(), 16) == 0);
  }
}

TEST_CASE("hello-web https twin: without an mDNS label the self-signed leaf has no dNSName") {
  random::seeded_source entropy(7);
  web_host::self_signed identity(random::entropy_ref(entropy), nullptr);
  const io::ipv4_address v4 = addr(2);
  identity.issue(std::span(&v4, 1));
  const auto leaf = x509::parse(identity.certificate());
  REQUIRE(leaf.has_value());
  std::size_t dns_names = 0, addresses = 0;
  x509::for_each_name(leaf->san, [&](const x509::general_name& n) {
    dns_names += n.type == x509::name_type::dns_name ? 1 : 0;
    addresses += n.type == x509::name_type::ip_address ? 1 : 0;
    return true;
  });
  CHECK_EQ(dns_names, 0u);
  CHECK_EQ(addresses, 1u);
}

TEST_CASE("hello-web https twin: a renamed self-signed identity names the new label from its "
          "next issue, and the same label is no rename") {
  random::seeded_source entropy(7);
  web_host::self_signed identity(random::entropy_ref(entropy), "vtr");
  const io::ipv4_address v4 = addr(2);
  CHECK(!identity.rename("vtr"));
  // A longer label, then a shorter one: the names follow each, nothing left of the last.
  CHECK(identity.rename("vtr-10"));
  CHECK_EQ(dns_names_of(identity.certificate()), std::vector<std::string>{"vtr.local"});
  identity.issue(std::span(&v4, 1));
  CHECK_EQ(dns_names_of(identity.certificate()), std::vector<std::string>{"vtr-10.local"});
  CHECK(identity.rename("vtr-2"));
  identity.issue(std::span(&v4, 1));
  CHECK_EQ(dns_names_of(identity.certificate()), std::vector<std::string>{"vtr-2.local"});
  CHECK(!identity.rename("vtr-2"));
  CHECK_EQ(identity.issued(), 3u);
}

TEST_CASE("hello-web https twin: a client pinning another key refuses the server") {
  twin t;
  t.tls_side->auth.pin = "sha256//AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=";
  const auto refused = t.request_secure("/");
  CHECK(!refused.handshake);
  CHECK_EQ(refused.code, 0);
  CHECK_EQ(t.tls_side->auth.refused, 1u);
  REQUIRE(t.sim.run_until([&] { return t.env.https->handshake_failures == 1; }, seconds(15)));
  CHECK_EQ(t.env.server->requests, 0u);
}

TEST_CASE("hello-web https twin: a client offering only a protocol the host lacks is refused") {
  twin t;
  t.tls_side->cfg.alpn = alpn_h3; // RFC 7301 3.2: no_application_protocol
  const auto refused = t.request_secure("/");
  CHECK(!refused.handshake);
  REQUIRE(t.sim.run_until([&] { return t.env.https->handshake_failures == 1; }, seconds(15)));
  CHECK_EQ(t.env.server->requests, 0u);
}

TEST_CASE("hello-web https twin: on a lossy, duplicating, reordering link HTTPS is answered") {
  const sim::link_config faults{
      .latency = microseconds(200), .jitter = microseconds(400), .loss = 0.05, .duplicate = 0.02};
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    twin t(seed, faults);
    const auto secure = t.request_secure("/items/0");
    CHECK_EQ(secure.code, 200);
    CHECK_EQ(secure.body, R"({"id":0,"name":"boot"})"sv);
    const auto h2 = t.request_h2({"/items/1", "/"});
    REQUIRE(h2.size() == 2);
    CHECK_EQ(h2[0].code, 200);
    CHECK_EQ(h2[0].body, R"({"id":1,"name":"serve"})"sv);
    CHECK_EQ(t.request("/").code, 200);
  }
}

TEST_CASE("hello-web https twin: with web::ipv6 the leaf is reissued for the SLAAC address, "
          "on the same key, and HTTPS/1.1 and HTTPS/2 answer over IPv6") {
  twin t(1, {}, true);
  REQUIRE(t.env.identity != nullptr && t.env.ipv6 != nullptr);
  const unsigned first = t.env.identity->issued();
  REQUIRE(t.sim.run_until([&] { return t.env.ipv6->global() != io::ipv6_address{}; }, seconds(30)));
  const io::ipv6_address slaac = t.env.ipv6->global();
  CHECK(std::memcmp(slaac.bytes.data(), hello_twin::prefix6.bytes.data(), 8) == 0);
  // The address watch reads the addresses once a second: the reissue follows within it.
  const auto names_slaac = [&] {
    const auto leaf = x509::parse(t.env.identity->certificate());
    bool found = false;
    if (leaf)
      x509::for_each_name(leaf->san, [&](const x509::general_name& n) {
        found = found || (n.type == x509::name_type::ip_address && n.value.size() == 16 &&
                          std::memcmp(n.value.data(), slaac.bytes.data(), 16) == 0);
        return true;
      });
    return found;
  };
  REQUIRE(t.sim.run_until(names_slaac, seconds(5)));
  CHECK(t.env.identity->issued() > first);
  // The client pins the key the host printed at start: a reissue keeps the key.
  const io::ipv6_endpoint to{slaac, 443};
  const auto secure = t.request_secure("/items/2", to);
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  CHECK_EQ(secure.body, R"({"id":2,"name":"ship"})"sv);
  std::string alpn;
  const auto h2 = t.request_h2({"/", "/cert"}, &alpn, to);
  CHECK_EQ(alpn, "h2"sv);
  REQUIRE(h2.size() == 2);
  CHECK_EQ(h2[0].code, 200);
  CHECK_EQ(h2[0].body, "Hello from vtr!\n"sv);
  // /cert names the reissued certificate.
  CHECK_EQ(h2[1].body, "sha256 " + std::string(t.env.identity->fingerprint()) + "\npin " +
                           std::string(t.env.identity->pin()) + "\n");
  CHECK_EQ(t.tls_side->auth.refused, 0u);
}

// The check the host makes when an application asks for web::mdns and web::https with
// credentials: the leaf's subjectAltName must cover <label>.local.
TEST_CASE("hello-web https twin: the test leaf covers vtr.local and no other mDNS name") {
  const std::span<const std::byte> chain[] = {
      std::as_bytes(std::span(web_app::credentials::leaf)),
      std::as_bytes(std::span(web_app::credentials::intermediate))};
  CHECK(web_host::leaf_covers(chain, "vtr.local"));
  CHECK(!web_host::leaf_covers(chain, "other.local"));
  CHECK(!web_host::leaf_covers(chain, "vtr"));
  CHECK(!web_host::leaf_covers(tls::certificate_chain{}, "vtr.local"));
  // The intermediate has no name for vtr.local: only the leaf counts.
  const std::span<const std::byte> intermediate_first[] = {chain[1], chain[0]};
  CHECK(!web_host::leaf_covers(intermediate_first, "vtr.local"));
  // The label the application gives, with ".local" added, passes (a panic otherwise).
  const web::tls_credentials credentials(
      chain, std::as_bytes(std::span<const std::uint8_t, 32>(web_app::credentials::key)));
  web_host::require_leaf_covers(credentials, "vtr");
}

// The choice between given credentials and a self-signed certificate is the option's type,
// so a host given credentials compiles nothing of the self-signed identity (the footprint
// gates hello_web_footprint_given_credentials and m1_footprint_uefi_tls check what links).
TEST_CASE("hello-web https twin: web::https{} and web::https{.credentials} are different types") {
  const std::span<const std::byte> chain[] = {std::as_bytes(std::span(web_app::credentials::leaf))};
  const web::tls_credentials credentials(
      chain, std::as_bytes(std::span<const std::uint8_t, 32>(web_app::credentials::key)));
  const auto made = web::https{};
  const auto given = web::https{.credentials = credentials};
  const auto made_on = web::https{.port = 8443};
  static_assert(std::is_same_v<decltype(made), const web::https<web::self_signed_credentials>>);
  static_assert(std::is_same_v<decltype(given), const web::https<web::tls_credentials>>);
  static_assert(std::is_same_v<decltype(made_on), decltype(made)>);
  static_assert(decltype(made)::self_signed && !decltype(given)::self_signed);
  // Both are HTTPS options to every host, and only the self-signed one holds no credentials.
  static_assert(web_host::https_option<decltype(made)> && web_host::https_option<decltype(given)>);
  static_assert(std::is_empty_v<web::self_signed_credentials>);
  static_assert(sizeof(made) < sizeof(given));
  static_assert(std::is_same_v<web_host::https_of<web::h2, decltype(given)>,
                               web::https<web::tls_credentials>>);
  static_assert(std::is_void_v<web_host::https_of<web::h2>>);
  CHECK_EQ(made.port, 443u);
  CHECK_EQ(made_on.port, 8443u);
  CHECK_EQ(given.credentials.chain.size(), 1u);
}
