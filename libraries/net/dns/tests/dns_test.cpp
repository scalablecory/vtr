// The stub resolver against scripted DNS servers, each on the native stack over a simulated
// segment; and the response parser on crafted messages.
//
// Sections, in order (each opens with a "// --- " banner): answers and the cache; negative
// answers; failures, retries and server order; forged and stray answers; the parser.
// `tools/check.py list "dns: <words>"` finds a case by name.
#include <vtr/net/testing/sim_network.hpp>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <vector>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/socket_source_contract.hpp>
#include <vtr/io/testing/stream_source_contract.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
// --- the scripted server -----------------------------------------------------------------------
struct record_spec {
  std::string owner;
  std::uint16_t type = dns::type_a;
  std::uint32_t ttl = 300;
  std::vector<std::byte> rdata; // an address, or a name in wire form for a CNAME
};
std::vector<std::byte> wire_name(const char* dotted) {
  dns::name n;
  VTR_ASSERT(n.assign(dotted));
  return {reinterpret_cast<const std::byte*>(n.bytes),
          reinterpret_cast<const std::byte*>(n.bytes) + n.size};
}
std::vector<std::byte> v4(io::ipv4_address a) {
  std::vector<std::byte> v(4);
  store_be32(v.data(), a.value);
  return v;
}

struct server_script {
  bool silent = false;
  std::uint8_t rcode = 0;
  bool truncated = false;
  std::vector<record_spec> answers;
  std::optional<std::pair<std::uint32_t, std::uint32_t>> soa; // TTL, MINIMUM
  bool ra = true;                                             // recursion available
  bool referral = false; // an NS record for the zone in the authority section
  // Forgeries sent before the real answer: another ID, another question, another port.
  bool forge_id = false, forge_question = false, forge_port = false;
  // Over TCP (a lab with TCP): how the server on port 53 behaves. `refuse`: no listener
  // (the stack answers the SYN with a reset).
  enum class tcp_mode : std::uint8_t {
    answer,    // the answer, untruncated, behind its length
    refuse,    // nobody listens
    reset,     // the query left unread and the connection closed: a reset
    stall,     // the query read, nothing sent back
    short_len, // a length of 5, shorter than any DNS header, and nothing after it
    oversize,  // a length of 4000, past the client's 2048-byte lease, and data after it
    early_end, // a length of 100, 10 bytes, then the end of the stream
    truncated, // the answer with TC set over TCP too
    other_id,  // an answer with another ID
    split,     // the answer one byte per write, the length's two bytes apart
  };
  tcp_mode tcp = tcp_mode::answer;
  unsigned tcp_queries = 0;
  bool tcp_framed = true;      // each query's length named exactly its bytes
  bool tcp_peer_ended = false; // the client closed the connection (FIN or reset)
  unsigned queries = 0;
  struct seen {
    std::uint16_t id = 0, flags = 0, port = 0;
    dns::name q;
    std::uint16_t type = 0;
    instant at{};
  };
  std::vector<seen> log;
};

std::vector<std::byte> answer_message(const server_script& sc, std::uint16_t id,
                                      const dns::reader::question& q, bool other_question) {
  std::vector<std::byte> out(1500);
  dns::writer w(out);
  std::uint16_t flags = dns::flag_qr | dns::flag_rd | sc.rcode;
  if (sc.ra)
    flags |= dns::flag_ra;
  if (sc.truncated)
    flags |= dns::flag_tc;
  w.write_header({id, flags, 1, static_cast<std::uint16_t>(sc.answers.size()),
                  static_cast<std::uint16_t>((sc.soa ? 1 : 0) + (sc.referral ? 1 : 0)), 0});
  dns::name qn = q.qname;
  if (other_question)
    VTR_ASSERT(qn.assign("other.example"));
  w.write_question(qn, q.type, dns::class_in);
  for (const auto& r : sc.answers) {
    dns::name o;
    VTR_ASSERT(o.assign(r.owner.c_str()));
    w.write_record(o, r.type, dns::class_in, r.ttl, r.rdata);
  }
  if (sc.soa) {
    std::vector<std::byte> rd = wire_name("ns.example");
    const auto mbox = wire_name("admin.example");
    rd.insert(rd.end(), mbox.begin(), mbox.end());
    for (std::uint32_t v : {1u, 7200u, 3600u, 1209600u, sc.soa->second}) {
      std::byte b[4];
      store_be32(b, v);
      rd.insert(rd.end(), b, b + 4);
    }
    dns::name zone;
    VTR_ASSERT(zone.assign("example"));
    w.write_record(zone, dns::type_soa, dns::class_in, sc.soa->first, rd);
  }
  if (sc.referral) {
    dns::name zone;
    VTR_ASSERT(zone.assign("example"));
    w.write_record(zone, dns::type_ns, dns::class_in, 3600, wire_name("ns.example"));
  }
  VTR_ASSERT(w.ok());
  out.resize(w.size());
  return out;
}

task<void> send_bytes(net::udp_socket& s, fixed_buffer_pool<2048, 8>& pool,
                      const std::vector<std::byte>& m, io::ipv4_endpoint to) {
  auto l = pool.try_acquire();
  std::memcpy(l.append(static_cast<std::uint32_t>(m.size())).data(), m.data(), m.size());
  (void)co_await s.send_to(std::move(l), to);
}

task<void> server(net::stack& st, server_script& sc, io::cancel_token stop, bool* done) {
  auto sock = st.udp_bind(dns::server_port);
  auto other = st.udp_bind(5353); // for the wrong-port forgery
  fixed_buffer_pool<2048, 8> pool;
  while (!stop.requested()) {
    auto c = co_await sock.receive_from(pool.try_acquire(), stop);
    if (!c.status)
      break;
    dns::reader r(c.buffer.bytes());
    auto h = r.read_header();
    dns::reader::question q;
    if (!h || !r.read_question(q))
      continue;
    ++sc.queries;
    sc.log.push_back({h->id, h->flags, c.status->source.port(), q.qname, q.type, st.now()});
    if (sc.silent)
      continue;
    const auto to = c.status->source;
    if (sc.forge_id)
      co_await send_bytes(sock, pool, answer_message(sc, h->id ^ 1, q, false), to);
    if (sc.forge_question)
      co_await send_bytes(sock, pool, answer_message(sc, h->id, q, true), to);
    if (sc.forge_port)
      co_await send_bytes(other, pool, answer_message(sc, h->id, q, false), to);
    co_await send_bytes(sock, pool, answer_message(sc, h->id, q, false), to);
  }
  *done = true;
}

// The server over TCP, by `sc.tcp`.
task<void> write_bytes(net::legacy::tcp_stream& s, fixed_buffer_pool<8192, 4>& pool,
                       std::span<const std::byte> m) {
  auto l = pool.try_acquire();
  std::memcpy(l.append(static_cast<std::uint32_t>(m.size())).data(), m.data(), m.size());
  (void)co_await io::write_all(s, std::move(l), {}, io::write_option::flush);
}
// Reads until the client ends the connection (its FIN or reset).
task<void> wait_for_end(net::legacy::tcp_stream& s, fixed_buffer_pool<8192, 4>& pool,
                        server_script& sc, io::cancel_token stop) {
  for (;;) {
    auto c = co_await s.read(pool.try_acquire(), stop);
    if (!c.status || *c.status == 0) {
      sc.tcp_peer_ended = !stop.requested();
      co_return;
    }
  }
}
task<void> serve_tcp(net::legacy::tcp_stream& s, server_script& sc, exec::executor& ex,
                     io::cancel_token stop) {
  using mode = server_script::tcp_mode;
  fixed_buffer_pool<8192, 4> pool;
  if (sc.tcp == mode::reset) {
    // Let the query arrive, then close with it unread: the stack sends a reset.
    (void)co_await io::pause_until(ex, ex.now() + milliseconds(20), stop);
    ++sc.tcp_queries;
    s.close();
    co_return;
  }
  auto l = pool.try_acquire();
  while (l.size() < 2 || l.size() < 2u + load_be16(l.bytes().data())) {
    auto c = co_await s.read(std::move(l), stop);
    l = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      co_return;
  }
  const std::size_t len = load_be16(l.bytes().data());
  sc.tcp_framed &= l.size() == len + 2;
  dns::reader r(l.bytes().subspan(2, len));
  auto h = r.read_header();
  dns::reader::question q;
  if (!h || !r.read_question(q))
    co_return;
  ++sc.tcp_queries;
  server_script full = sc;
  full.truncated = sc.tcp == mode::truncated;
  const auto msg = answer_message(full, sc.tcp == mode::other_id ? h->id ^ 1 : h->id, q, false);
  std::vector<std::byte> out(2);
  store_be16(out.data(), static_cast<std::uint16_t>(msg.size()));
  out.insert(out.end(), msg.begin(), msg.end());
  switch (sc.tcp) {
  case mode::stall:
    break;
  case mode::short_len: // the length alone: a client that waited for its bytes would stall
    out.assign(2, std::byte{0});
    store_be16(out.data(), 5);
    co_await write_bytes(s, pool, out);
    break;
  case mode::oversize:
    out.assign(3000, std::byte{0});
    store_be16(out.data(), 4000);
    co_await write_bytes(s, pool, out);
    break;
  case mode::early_end:
    out.assign(12, std::byte{0});
    store_be16(out.data(), 100);
    co_await write_bytes(s, pool, out);
    (void)s.shutdown_write();
    break;
  case mode::split:
    for (std::size_t i = 0; i < out.size(); ++i) {
      co_await write_bytes(s, pool, std::span(out).subspan(i, 1));
      (void)co_await io::pause_until(ex, ex.now() + milliseconds(1), stop);
    }
    break;
  default:
    co_await write_bytes(s, pool, out);
    break;
  }
  co_await wait_for_end(s, pool, sc, stop);
}
task<void> tcp_server(net::stack& st, server_script& sc, exec::executor& ex, io::cancel_token stop,
                      bool* done) {
  auto l = net::legacy::tcp_listen(st, dns::server_port);
  VTR_ASSERT(l.has_value());
  while (!stop.requested()) {
    auto s = co_await l->accept(stop);
    if (!s)
      break;
    co_await serve_tcp(*s, sc, ex, stop);
  }
  *done = true;
}

// --- the setup ---------------------------------------------------------------------------------
// `V6`: the client asks over a dual-stack `udp6_socket`, the IPv4 servers at their mapped
// addresses (::ffff:10.0.0.1). `Tcp`: the resolver has a stream source and asks again over
// TCP after a truncated answer; the servers listen on TCP port 53 too (make() starts them,
// by their scripts' `tcp`).
template <std::size_t Slots = 8, bool V6 = false, bool Tcp = false>
struct lab {
  using source_type =
      std::conditional_t<V6, net::legacy::udp6_socket_source, net::legacy::udp_socket_source>;
  using streams_type = std::conditional_t<
      Tcp, std::conditional_t<V6, net::legacy::tcp6_stream_source, net::legacy::tcp_stream_source>,
      dns::no_streams>;
  using resolver_type =
      dns::resolver<source_type, exec::executor, Slots, vtr::alloc::default_pool, streams_type>;
  using endpoint = typename resolver_type::endpoint;
  explicit lab(unsigned servers = 1) {
    n.add_host(1); // the servers, 10.0.0.1 and 10.0.0.3
    n.add_host(2); // the client, 10.0.0.2
    if (servers > 1)
      n.add_host(3);
    sockets.s = &n.hosts[1]->net;
    if constexpr (Tcp)
      streams.s = &n.hosts[1]->net;
    for (unsigned i = 0; i < servers; ++i)
      n.ex.spawn(server(server_stack(i), scripts[i], stop.token(), &done[i]));
    server_count = servers;
  }
  ~lab() {
    stop.request_cancel();
    n.run_until(
        [&] {
          for (unsigned i = 0; i < server_count; ++i)
            if (!done[i] || (tcp_started[i] && !tcp_done[i]))
              return false;
          return true;
        },
        seconds(5));
  }
  net::stack& server_stack(unsigned i) { return n.hosts[i == 0 ? 0 : 2]->net; }
  net::testing::basic_sim_network<V6 ? net::testing::with_ipv6 : net::stack_protocols{}> n;
  server_script scripts[2];
  bool done[2] = {false, false};
  bool tcp_started[2] = {false, false}, tcp_done[2] = {false, false};
  unsigned server_count = 1;
  io::cancel_source stop;
  fixed_buffer_pool<2048, 8> pool;
  source_type sockets{}; // the client's stack, set once it exists
  [[no_unique_address]] streams_type streams{};
  dns::config cfg{.seed = {0x646e, 0x7331}};

  task<void> lookup(resolver_type& r, const char* name, std::uint16_t type, dns::result* out,
                    bool* finished) {
    *out = co_await r.resolve(name, type);
    *finished = true;
  }
  // Resolves `name` and runs the network until the answer comes.
  dns::result resolve(resolver_type& r, const char* name, std::uint16_t type = dns::type_a) {
    dns::result out;
    bool finished = false;
    n.ex.spawn(lookup(r, name, type, &out, &finished));
    VTR_ASSERT(n.run_until([&] { return finished; }, seconds(120)));
    return out;
  }
  resolver_type make() {
    resolver_type r = [&] {
      if constexpr (Tcp) {
        for (unsigned i = 0; i < server_count; ++i)
          if (!tcp_started[i] && scripts[i].tcp != server_script::tcp_mode::refuse) {
            tcp_started[i] = true;
            n.ex.spawn(tcp_server(server_stack(i), scripts[i], n.ex, stop.token(), &tcp_done[i]));
          }
        return resolver_type(sockets, streams, n.ex, pool, cfg);
      } else {
        return resolver_type(sockets, n.ex, pool, cfg);
      }
    }();
    std::vector<endpoint> eps{at(addr(1), 0)};
    if (server_count > 1)
      eps.push_back(at(addr(3), 53));
    r.set_servers(eps);
    return r;
  }
  static endpoint at(io::ipv4_address a, std::uint16_t port) {
    if constexpr (V6)
      return {io::ipv6_address::mapped(a), port};
    else
      return {a, port};
  }
};

const io::ipv4_address web = io::ipv4_address::from_octets(192, 0, 2, 10);
const io::ipv4_address web2 = io::ipv4_address::from_octets(192, 0, 2, 11);

// Advances the network's clock by `d`.
template <class Lab>
void advance(Lab& t, duration d) {
  const instant until = t.n.w.now() + d;
  t.n.w.at(until, [] {});
  t.n.run_until([&] { return t.n.w.now() >= until; }, d + seconds(1));
}
} // namespace

// --- answers and the cache ---------------------------------------------------------------------

TEST_CASE("dns: an A record is resolved, cached for its TTL, and asked again after it") {
  lab t;
  t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  auto a = t.resolve(r, "www.example");
  REQUIRE(a.code == dns::status::ok);
  REQUIRE(a.count == 1u);
  CHECK(a.v4(0) == web);
  CHECK(!a.from_cache);
  // The query: recursion desired, one question, to port 53.
  REQUIRE(t.scripts[0].log.size() == 1u);
  CHECK(t.scripts[0].log[0].flags & dns::flag_rd);
  CHECK_EQ(t.scripts[0].log[0].type, dns::type_a);
  advance(t, seconds(30));
  auto b = t.resolve(r, "WWW.Example"); // names compare without case
  CHECK(b.code == dns::status::ok);
  CHECK(b.from_cache);
  CHECK_EQ(t.scripts[0].queries, 1u);
  advance(t, seconds(31));
  auto c = t.resolve(r, "www.example");
  CHECK(!c.from_cache);
  CHECK_EQ(t.scripts[0].queries, 2u);
  CHECK_EQ(r.stats().cache_hits, 1u);
}

TEST_CASE("dns: a CNAME chain is followed to the addresses, with the least TTL") {
  lab t;
  t.scripts[0].answers = {{"www.example", dns::type_cname, 30, wire_name("web.example")},
                          {"web.example", dns::type_cname, 300, wire_name("host.example")},
                          {"host.example", dns::type_a, 600, v4(web)},
                          {"host.example", dns::type_a, 600, v4(web2)},
                          {"stray.example", dns::type_a, 600, v4(addr(99))}};
  auto r = t.make();
  const instant before = t.n.w.now();
  auto a = t.resolve(r, "www.example");
  REQUIRE(a.code == dns::status::ok);
  REQUIRE(a.count == 2u);
  CHECK(a.v4(0) == web);
  CHECK(a.v4(1) == web2);
  CHECK(a.expires - before <= seconds(30));
  CHECK(a.expires - before >= seconds(29));
}

TEST_CASE("dns: AAAA records are resolved; the types are cached apart") {
  lab t;
  const auto v6addr = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x10);
  t.scripts[0].answers = {
      {"www.example", dns::type_aaaa, 300,
       std::vector<std::byte>(reinterpret_cast<const std::byte*>(v6addr.bytes.data()),
                              reinterpret_cast<const std::byte*>(v6addr.bytes.data()) + 16)},
      {"www.example", dns::type_a, 300, v4(web)}};
  auto r = t.make();
  auto a = t.resolve(r, "www.example", dns::type_aaaa);
  REQUIRE(a.code == dns::status::ok);
  REQUIRE(a.count == 1u);
  CHECK(a.v6(0) == v6addr);
  auto b = t.resolve(r, "www.example", dns::type_a);
  CHECK(!b.from_cache);
  CHECK(b.v4(0) == web);
  CHECK_EQ(t.scripts[0].queries, 2u);
}

TEST_CASE("dns: TTLs are capped, a TTL of 0 is not cached, and one with the top bit set is 0") {
  lab t;
  t.cfg.max_ttl = 100;
  t.scripts[0].answers = {{"long.example", dns::type_a, 100000, v4(web)}};
  auto r = t.make();
  const instant before = t.n.w.now();
  auto a = t.resolve(r, "long.example");
  CHECK(a.expires - before <= seconds(100));
  t.scripts[0].answers = {{"zero.example", dns::type_a, 0, v4(web)}};
  (void)t.resolve(r, "zero.example");
  (void)t.resolve(r, "zero.example");
  t.scripts[0].answers = {{"huge.example", dns::type_a, 0x80000001u, v4(web)}};
  (void)t.resolve(r, "huge.example");
  (void)t.resolve(r, "huge.example");
  CHECK_EQ(t.scripts[0].queries, 5u);
}

TEST_CASE("dns: a full cache gives up the entry that ends first") {
  lab<2> t;
  auto r = t.make();
  t.scripts[0].answers = {{"a.example", dns::type_a, 100, v4(web)}};
  (void)t.resolve(r, "a.example");
  t.scripts[0].answers = {{"b.example", dns::type_a, 50, v4(web)}};
  (void)t.resolve(r, "b.example");
  t.scripts[0].answers = {{"c.example", dns::type_a, 200, v4(web)}};
  (void)t.resolve(r, "c.example");
  CHECK_EQ(r.stats().evictions, 1u);
  CHECK(t.resolve(r, "a.example").from_cache);
  CHECK(t.resolve(r, "c.example").from_cache);
  t.scripts[0].answers = {{"b.example", dns::type_a, 50, v4(web)}};
  CHECK(!t.resolve(r, "b.example").from_cache);
}

TEST_CASE("dns: an answer with TTL 0 does not take a cache slot") {
  lab<1> t;
  auto r = t.make();
  t.scripts[0].answers = {{"a.example", dns::type_a, 100, v4(web)}};
  (void)t.resolve(r, "a.example");
  t.scripts[0].answers = {{"zero.example", dns::type_a, 0, v4(web)}};
  CHECK(t.resolve(r, "zero.example").code == dns::status::ok);
  CHECK(t.resolve(r, "a.example").from_cache);
  CHECK_EQ(r.stats().evictions, 0u);
}

namespace {
template <class Named, class E>
task<void> locate(Named& n, std::optional<dns::located<E>>* out, bool* done) {
  *out = co_await n.resolve({});
  *done = true;
}
} // namespace

TEST_CASE("dns: named_endpoint gives the first address with the service's port and the "
          "answer's end; a failed lookup gives none") {
  lab t;
  t.scripts[0].answers = {{"ntp.example", dns::type_a, 120, v4(web)},
                          {"ntp.example", dns::type_a, 120, v4(web2)}};
  auto r = t.make();
  dns::named_endpoint named(r, "ntp.example", 123);
  std::optional<dns::located<io::ipv4_endpoint>> got;
  bool done = false;
  const instant before = t.n.w.now();
  t.n.ex.spawn(locate(named, &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  REQUIRE(got.has_value());
  CHECK(got->server == io::ipv4_endpoint{web, 123});
  CHECK(got->expires - before <= seconds(120));
  CHECK(got->expires - before >= seconds(119));

  t.scripts[0].rcode = 3;
  dns::named_endpoint missing(r, "missing.example", 123);
  done = false;
  t.n.ex.spawn(locate(missing, &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  CHECK(!got.has_value());
}

TEST_CASE("dns: over a dual-stack socket named_endpoint asks for AAAA and gives an IPv6 "
          "endpoint; an IPv4 server is reached at its mapped address") {
  lab<8, true> t;
  const auto v6addr = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x7b);
  t.scripts[0].answers = {
      {"ntp.example", dns::type_aaaa, 60,
       std::vector<std::byte>(reinterpret_cast<const std::byte*>(v6addr.bytes.data()),
                              reinterpret_cast<const std::byte*>(v6addr.bytes.data()) + 16)},
      {"ntp.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  dns::named_endpoint named(r, "ntp.example", 123);
  std::optional<dns::located<io::ipv6_endpoint>> got;
  bool done = false;
  const instant before = t.n.w.now();
  t.n.ex.spawn(locate(named, &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  REQUIRE(got.has_value());
  CHECK(got->server == io::ipv6_endpoint{v6addr, 123});
  CHECK(got->expires - before <= seconds(60));
  REQUIRE(t.scripts[0].log.size() == 1u);
  CHECK_EQ(t.scripts[0].log[0].type, dns::type_aaaa);
}

TEST_CASE("dns: over a dual-stack socket named_endpoint falls back to an A record, mapped, when "
          "the name has no AAAA") {
  // Review P9A-15: an IPv4-only NTP server is reachable from a dual-stack socket.
  lab<8, true> t;
  t.scripts[0].answers = {{"ntp.example", dns::type_a, 60, v4(web)}};
  t.scripts[0].soa = {{60, 60}}; // the AAAA query: no data
  auto r = t.make();
  dns::named_endpoint named(r, "ntp.example", 123);
  std::optional<dns::located<io::ipv6_endpoint>> got;
  bool done = false;
  t.n.ex.spawn(locate(named, &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  REQUIRE(got.has_value());
  CHECK(got->server == io::ipv6_endpoint{io::ipv6_address::mapped(web), 123});
  REQUIRE(t.scripts[0].log.size() == 2u);
  CHECK_EQ(t.scripts[0].log[0].type, dns::type_aaaa);
  CHECK_EQ(t.scripts[0].log[1].type, dns::type_a);
}

namespace {
template <class Named, class E>
task<void> locate_all(Named& n, std::span<E> out, std::optional<dns::located_set>* got,
                      bool* done) {
  *got = co_await n.resolve_all(out, {});
  *done = true;
}
} // namespace

TEST_CASE("dns: named_pool gives every address with the service's port, at most the span's "
          "size; a failed lookup gives none") {
  lab t;
  t.scripts[0].answers = {{"pool.example", dns::type_a, 120, v4(web)},
                          {"pool.example", dns::type_a, 90, v4(web2)}};
  auto r = t.make();
  dns::named_pool named(r, "pool.example", 123);
  CHECK(std::string_view(named.host()) == "pool.example");
  io::ipv4_endpoint out[3]{};
  std::optional<dns::located_set> got;
  bool done = false;
  const instant before = t.n.w.now();
  t.n.ex.spawn(locate_all(named, std::span<io::ipv4_endpoint>(out), &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  REQUIRE(got.has_value());
  CHECK_EQ(got->count, 2u);
  CHECK(out[0] == (io::ipv4_endpoint{web, 123}));
  CHECK(out[1] == (io::ipv4_endpoint{web2, 123}));
  CHECK(got->expires - before <= seconds(90)); // the answer's least TTL
  CHECK(got->expires - before >= seconds(89));
  // A span of one takes the first.
  done = false;
  t.n.ex.spawn(locate_all(named, std::span<io::ipv4_endpoint>(out, 1), &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  REQUIRE(got.has_value());
  CHECK_EQ(got->count, 1u);

  t.scripts[0].rcode = 3;
  dns::named_pool missing(r, "missing.example", 123);
  done = false;
  t.n.ex.spawn(locate_all(missing, std::span<io::ipv4_endpoint>(out), &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  CHECK(!got.has_value());
}

TEST_CASE("dns: over a dual-stack socket named_pool gives the AAAA addresses, then the A "
          "ones mapped") {
  lab<8, true> t;
  const auto v6addr = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x7b);
  t.scripts[0].answers = {
      {"pool.example", dns::type_aaaa, 300,
       std::vector<std::byte>(reinterpret_cast<const std::byte*>(v6addr.bytes.data()),
                              reinterpret_cast<const std::byte*>(v6addr.bytes.data()) + 16)},
      {"pool.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  dns::named_pool named(r, "pool.example", 123);
  io::ipv6_endpoint out[4]{};
  std::optional<dns::located_set> got;
  bool done = false;
  const instant before = t.n.w.now();
  t.n.ex.spawn(locate_all(named, std::span<io::ipv6_endpoint>(out), &got, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(30)));
  REQUIRE(got.has_value());
  CHECK_EQ(got->count, 2u);
  CHECK(out[0] == (io::ipv6_endpoint{v6addr, 123}));
  CHECK(out[1] == (io::ipv6_endpoint{io::ipv6_address::mapped(web), 123}));
  // The A answer ends first: 60 s from its query, sent after the AAAA one's answer.
  CHECK_EQ((got->expires - before).ns / 1'000'000'000, 60);
}

// --- negative answers --------------------------------------------------------------------------

TEST_CASE("dns: NXDOMAIN with an SOA is cached for the SOA's lesser TTL; without one it is not") {
  lab t;
  t.scripts[0].rcode = 3;
  t.scripts[0].soa = {{900, 60}}; // MINIMUM 60 below the record's TTL
  auto r = t.make();
  auto a = t.resolve(r, "nope.example");
  CHECK(a.code == dns::status::no_such_name);
  advance(t, seconds(59));
  auto b = t.resolve(r, "nope.example");
  CHECK(b.code == dns::status::no_such_name);
  CHECK(b.from_cache);
  advance(t, seconds(2));
  (void)t.resolve(r, "nope.example");
  CHECK_EQ(t.scripts[0].queries, 2u);
  CHECK_EQ(r.stats().negative_hits, 1u);

  t.scripts[0].soa.reset();
  (void)t.resolve(r, "gone.example");
  (void)t.resolve(r, "gone.example");
  CHECK_EQ(t.scripts[0].queries, 4u);
}

TEST_CASE("dns: a name without records of the type is no data, cached by its SOA") {
  lab t;
  t.scripts[0].soa = {{30, 300}};
  auto r = t.make();
  auto a = t.resolve(r, "www.example", dns::type_aaaa);
  CHECK(a.code == dns::status::no_data);
  CHECK(t.resolve(r, "www.example", dns::type_aaaa).from_cache);
  advance(t, seconds(31));
  CHECK(!t.resolve(r, "www.example", dns::type_aaaa).from_cache);
}

TEST_CASE("dns: a negative answer is cached for at most max_negative_ttl") {
  lab t;
  t.cfg.max_negative_ttl = 100;
  t.scripts[0].rcode = 3;
  t.scripts[0].soa = {{90000, 90000}};
  auto r = t.make();
  (void)t.resolve(r, "nope.example");
  advance(t, seconds(99));
  CHECK(t.resolve(r, "nope.example").from_cache);
  advance(t, seconds(2));
  CHECK(!t.resolve(r, "nope.example").from_cache);
  CHECK_EQ(t.scripts[0].queries, 2u);
}

// --- failures, retries and server order --------------------------------------------------------

TEST_CASE("dns: SERVFAIL, REFUSED or a truncated answer (without TCP) moves to the next server") {
  for (int variant = 0; variant < 3; ++variant) {
    lab t(2);
    if (variant == 0)
      t.scripts[0].rcode = 2;
    else if (variant == 1)
      t.scripts[0].rcode = 5;
    else
      t.scripts[0].truncated = true;
    t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(addr(99))}};
    t.scripts[1].answers = {{"www.example", dns::type_a, 60, v4(web)}};
    auto r = t.make();
    auto a = t.resolve(r, "www.example");
    REQUIRE(a.code == dns::status::ok);
    CHECK(a.v4(0) == web);
    CHECK_EQ(t.scripts[0].queries, 1u);
    CHECK_EQ(t.scripts[1].queries, 1u);
  }
}

// --- TCP after a truncated answer (RFC 7766) ---------------------------------------------------

namespace {
using tcp_lab = lab<8, false, true>;
using mode = server_script::tcp_mode;
task<void> tcp_lookup(tcp_lab::resolver_type& r, io::cancel_token stop, dns::result* out,
                      bool* finished) {
  *out = co_await r.resolve("www.example", dns::type_a, stop);
  *finished = true;
}
} // namespace

TEST_CASE("dns: a truncated answer is asked again over TCP, framed by its length, and the "
          "connection closed after it (RFC 7766)") {
  for (const mode m : {mode::answer, mode::split}) {
    tcp_lab t;
    t.scripts[0].truncated = true;
    t.scripts[0].tcp = m;
    t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)},
                            {"www.example", dns::type_a, 60, v4(web2)}};
    auto r = t.make();
    const instant before = t.n.w.now();
    auto a = t.resolve(r, "www.example");
    REQUIRE(a.code == dns::status::ok);
    REQUIRE(a.count == 2u);
    CHECK(a.v4(0) == web);
    CHECK(a.v4(1) == web2);
    // The TTL counts from the TCP query, sent after the UDP one.
    CHECK(a.expires - before >= seconds(60));
    CHECK(a.expires - before < seconds(61));
    CHECK_EQ(t.scripts[0].queries, 1u);
    CHECK_EQ(t.scripts[0].tcp_queries, 1u);
    CHECK(t.scripts[0].tcp_framed);
    CHECK_EQ(r.stats().truncated, 1u);
    CHECK_EQ(r.tcp_stats().queries, 1u);
    CHECK_EQ(r.tcp_stats().failures, 0u);
    // One question per connection: the client ends it once the answer is in.
    REQUIRE(t.n.run_until([&] { return t.scripts[0].tcp_peer_ended; }, seconds(5)));
    // Cached as a UDP answer would be.
    CHECK(t.resolve(r, "www.example").from_cache);
  }
}

TEST_CASE("dns: over TCP a refused or reset connection, a short or oversize length, an early "
          "end, a truncated answer or another ID moves to the next server") {
  for (const mode m : {mode::refuse, mode::reset, mode::short_len, mode::oversize, mode::early_end,
                       mode::truncated, mode::other_id}) {
    tcp_lab t(2);
    t.scripts[0].truncated = true;
    t.scripts[0].tcp = m;
    t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(addr(99))}};
    t.scripts[1].answers = {{"www.example", dns::type_a, 60, v4(web)}};
    auto r = t.make();
    const instant before = t.n.w.now();
    auto a = t.resolve(r, "www.example");
    REQUIRE(a.code == dns::status::ok);
    CHECK(a.v4(0) == web);
    // At once: none of these waits for the attempt's time to run out.
    CHECK(t.n.w.now() - before < seconds(1));
    CHECK_EQ(t.scripts[0].tcp_queries, m == mode::refuse ? 0u : 1u);
    CHECK_EQ(t.scripts[1].queries, 1u);
    CHECK_EQ(t.scripts[1].tcp_queries, 0u);
    CHECK_EQ(r.tcp_stats().queries, 1u);
    CHECK_EQ(r.tcp_stats().failures, 1u);
    CHECK_EQ(r.tcp_stats().timeouts, 0u);
    CHECK_EQ(r.tcp_stats().too_long, m == mode::oversize ? 1u : 0u);
    if (m != mode::refuse && m != mode::reset)
      CHECK(t.n.run_until([&] { return t.scripts[0].tcp_peer_ended; }, seconds(5)));
  }
}

TEST_CASE("dns: a TCP server that stalls is given up after the attempt's wait, and the "
          "connection closed") {
  tcp_lab t;
  t.scripts[0].truncated = true;
  t.scripts[0].tcp = mode::stall;
  t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  const instant before = t.n.w.now();
  auto a = t.resolve(r, "www.example");
  CHECK(a.code == dns::status::timed_out);
  // Three rounds (2 s, 4 s and 4 s), each a truncated UDP answer and a TCP query left
  // unanswered.
  const duration took = t.n.w.now() - before;
  CHECK(took >= seconds(10));
  CHECK(took < seconds(11));
  CHECK_EQ(t.scripts[0].tcp_queries, 3u);
  CHECK_EQ(r.tcp_stats().queries, 3u);
  CHECK_EQ(r.tcp_stats().timeouts, 3u);
  CHECK(t.n.run_until([&] { return t.scripts[0].tcp_peer_ended; }, seconds(5)));
}

TEST_CASE("dns: over a dual-stack source the TCP retry reaches a mapped IPv4 server") {
  lab<8, true, true> t;
  t.scripts[0].truncated = true;
  t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  auto a = t.resolve(r, "www.example");
  REQUIRE(a.code == dns::status::ok);
  CHECK(a.v4(0) == web);
  CHECK_EQ(t.scripts[0].tcp_queries, 1u);
  CHECK_EQ(r.tcp_stats().failures, 0u);
}

TEST_CASE("dns: a canceled lookup ends its TCP query with canceled") {
  tcp_lab t;
  t.scripts[0].truncated = true;
  t.scripts[0].tcp = mode::stall;
  auto r = t.make();
  io::cancel_source stop;
  dns::result out;
  bool finished = false;
  t.n.ex.spawn(tcp_lookup(r, stop.token(), &out, &finished));
  REQUIRE(t.n.run_until([&] { return t.scripts[0].tcp_queries == 1u; }, seconds(5)));
  stop.request_cancel();
  REQUIRE(t.n.run_until([&] { return finished; }, seconds(1)));
  CHECK(out.code == dns::status::canceled);
  CHECK_EQ(r.tcp_stats().timeouts, 0u);
  CHECK(t.n.run_until([&] { return t.scripts[0].tcp_peer_ended; }, seconds(5)));
}

TEST_CASE("dns: silent servers are tried in order, the wait doubling after the first round, then "
          "the lookup times out") {
  lab t(2);
  t.scripts[0].silent = t.scripts[1].silent = true;
  auto r = t.make();
  const instant before = t.n.w.now();
  auto a = t.resolve(r, "www.example");
  CHECK(a.code == dns::status::timed_out);
  // 2 s per server, then 4 s each, twice: 20 s in all.
  const auto& l0 = t.scripts[0].log;
  const auto& l1 = t.scripts[1].log;
  REQUIRE(l0.size() == 3u);
  REQUIRE(l1.size() == 3u);
  // (The first query to the second server waits for ARP: a few milliseconds.)
  CHECK(l1[0].at - l0[0].at >= seconds(2));
  CHECK(l0[1].at - l1[0].at >= milliseconds(1990));
  CHECK(l1[1].at - l0[1].at >= seconds(4));
  CHECK(l0[2].at - l1[1].at >= seconds(4));
  CHECK(l1[2].at - l0[2].at >= seconds(4));
  CHECK(t.n.w.now() - before >= seconds(20));
  CHECK(t.n.w.now() - before < seconds(21));
  // Each query its own ID and source port (RFC 5452 9.2, 10).
  CHECK(l0[0].id != l0[1].id);
  CHECK(l0[0].port != l0[1].port);
  CHECK(l0[0].port != l1[0].port);
}

namespace {
// A lookup_watch that records each wait it is told, with the clock's time then, and each end.
struct wait_record {
  dns::lookup_wait<lab<>::endpoint> wait;
  instant told;
  bool ended = false;
};
struct recorded_waits {
  lab<>* world = nullptr; // whose clock tells when a wait was told
  std::vector<wait_record> waits;
  unsigned ends = 0; // waited() calls, counted whether or not one was open
  void waiting(const dns::lookup_wait<lab<>::endpoint>& started) noexcept {
    waits.push_back({.wait = started, .told = world->n.w.now()});
  }
  void waited() noexcept {
    ++ends;
    if (!waits.empty())
      waits.back().ended = true;
  }
};
static_assert(dns::lookup_watch<recorded_waits, lab<>::endpoint>);

task<void> watched_lookup(lab<>::resolver_type& r, const char* name, recorded_waits* watch,
                          dns::result* out, bool* finished) {
  *out = co_await r.resolve(name, dns::type_a, {}, *watch);
  *finished = true;
}
// `name` looked up through `r` with `watch`, the network run until the answer comes.
dns::result watched(lab<>& t, lab<>::resolver_type& r, const char* name, recorded_waits& watch) {
  dns::result out;
  bool finished = false;
  watch.world = &t;
  t.n.ex.spawn(watched_lookup(r, name, &watch, &out, &finished));
  VTR_ASSERT(t.n.run_until([&] { return finished; }, seconds(120)));
  return out;
}
} // namespace

TEST_CASE("dns: a watched lookup is told each query's wait, its server and the deadline armed "
          "for its answer, and each wait's end") {
  lab t(2);
  t.scripts[0].silent = t.scripts[1].silent = true;
  auto r = t.make();
  recorded_waits watch;
  auto a = watched(t, r, "www.example", watch);
  CHECK(a.code == dns::status::timed_out);
  REQUIRE(watch.waits.size() == 6u);
  CHECK_EQ(watch.ends, 6u);
  const lab<>::endpoint first = lab<>::at(addr(1), 53), second = lab<>::at(addr(3), 53);
  // The servers in order each round, the first round's 2 s, then 4 s for each of the next
  // two, each from the moment its query left (the server's log has it a link's delay later).
  const lab<>::endpoint servers[] = {first, second, first, second, first, second};
  const duration waits[] = {seconds(2), seconds(2), seconds(4), seconds(4), seconds(4), seconds(4)};
  const auto* logs = t.scripts;
  for (std::size_t i = 0; i < 6; ++i) {
    const wait_record& w = watch.waits[i];
    CHECK(w.wait.what == dns::lookup_wait<lab<>::endpoint>::on::answer);
    CHECK(w.wait.server == servers[i]);
    CHECK(w.ended);
    const instant asked = logs[i % 2].log[i / 2].at;
    CHECK(w.wait.until > asked + waits[i] - milliseconds(10));
    CHECK(w.wait.until <= asked + waits[i]);
    CHECK(w.told <= asked); // told once the query left, before it arrived
    CHECK(w.wait.until - w.told >= waits[i] - milliseconds(10));
  }
  // The last wait's deadline is the lookup's end.
  CHECK(watch.waits[5].wait.until <= t.n.w.now());
  CHECK(t.n.w.now() - watch.waits[5].wait.until < milliseconds(1));
}

TEST_CASE("dns: a watched lookup that is answered is told one wait and its end; one from the "
          "cache or an address as text is told none") {
  lab t;
  t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  recorded_waits asked;
  CHECK(watched(t, r, "www.example", asked).code == dns::status::ok);
  REQUIRE(asked.waits.size() == 1u);
  CHECK_EQ(asked.ends, 1u);
  CHECK(asked.waits[0].wait.server == lab<>::at(addr(1), 53));
  CHECK(asked.waits[0].wait.until - asked.waits[0].told == seconds(2));
  recorded_waits cached;
  CHECK(watched(t, r, "www.example", cached).from_cache);
  CHECK(cached.waits.empty());
  CHECK_EQ(cached.ends, 0u);
  recorded_waits given;
  CHECK(watched(t, r, "192.0.2.1", given).code == dns::status::ok);
  CHECK(given.waits.empty());
  CHECK_EQ(given.ends, 0u);
  CHECK_EQ(t.scripts[0].queries, 1u);
}

TEST_CASE("dns: each query's source port is drawn at random, not the one after the last") {
  // RFC 5452 10: a port learned from one query must not give the next away (review P9A-1).
  lab t(2);
  t.scripts[0].silent = t.scripts[1].silent = true;
  auto r = t.make();
  (void)t.resolve(r, "www.example");
  const auto& l0 = t.scripts[0].log;
  const auto& l1 = t.scripts[1].log;
  REQUIRE(l0.size() == 3u);
  REQUIRE(l1.size() == 3u);
  const int ports[] = {l0[0].port, l1[0].port, l0[1].port, l1[1].port, l0[2].port, l1[2].port};
  for (int i = 1; i < 6; ++i) {
    CHECK(ports[i] != ports[i - 1] + 1);
    CHECK(ports[i] != ports[i - 1] - 1);
  }
}

namespace {
// The socket source contract on the native stack: the client's sockets, a peer on another
// host of the simulated segment. The source is converted (decision 0096): open() returns
// the socket and throws a failure to bind.
struct native_source_fixture {
  using source_type = net::udp_socket_source;
  net::testing::sim_network n;
  fixed_buffer_pool<2048, 16> pool;
  source_type src{nullptr};
  net::udp_socket peer_sock;
  native_source_fixture() {
    n.add_host(1);
    n.add_host(2);
    src.s = &n.hosts[1]->net;
    peer_sock = n.hosts[0]->net.udp_bind(4000);
  }
  source_type& source() { return src; }
  net::udp_socket& peer() { return peer_sock; }
  io::ipv4_endpoint peer_endpoint() const { return {addr(1), 4000}; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) {
    bool done = false;
    n.ex.spawn(mark_done(std::move(t), &done));
    return n.run_until([&] { return done; }, seconds(10));
  }
  static task<void> mark_done(task<void> t, bool* done) {
    co_await std::move(t);
    *done = true;
  }
};
bool native_source_case(const char* name) {
  native_source_fixture f;
  const auto r = io::testing::run_socket_source_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", r.suite_case, r.expr,
                 r.line);
  return r.ok();
}
} // namespace

TEST_CASE("dns: socket source contract (native stack): two sockets at once, each on its own "
          "port") {
  CHECK(native_source_case("fresh"));
}
TEST_CASE("dns: socket source contract (native stack): successive ports follow no stride") {
  CHECK(native_source_case("unpredictable"));
}

namespace {
// The stream source contract on the native stack (`net::tcp_stream_source`, the
// resolver's TCP retry): a listener on another host of the segment, a port with none. The
// source is converted (decision 0096): a refusal throws.
struct native_stream_source_fixture {
  using source_type = net::tcp_stream_source;
  net::testing::sim_network n;
  fixed_buffer_pool<2048, 16> pool;
  source_type src{nullptr};
  net::tcp_listener l;
  native_stream_source_fixture() {
    n.add_host(1);
    n.add_host(2);
    src.s = &n.hosts[1]->net;
    l = n.hosts[0]->net.tcp_listen(4000);
  }
  source_type& source() { return src; }
  net::tcp_listener& listener() { return l; }
  io::ipv4_endpoint listener_endpoint() const { return {addr(1), 4000}; }
  io::ipv4_endpoint closed_endpoint() const { return {addr(1), 4001}; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) {
    bool done = false;
    n.ex.spawn(native_source_fixture::mark_done(std::move(t), &done));
    return n.run_until([&] { return done; }, seconds(10));
  }
};
bool native_stream_source_case(const char* name) {
  native_stream_source_fixture f;
  const auto r = io::testing::run_stream_source_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", r.suite_case, r.expr,
                 r.line);
  return r.ok();
}
} // namespace

TEST_CASE("dns: stream source contract (native stack): a connection carries bytes both ways") {
  CHECK(native_stream_source_case("connects"));
}
TEST_CASE("dns: stream source contract (native stack): a port nobody listens on refuses") {
  CHECK(native_stream_source_case("refused"));
}
TEST_CASE("dns: stream source contract (native stack): a canceled token gives no stream") {
  CHECK(native_stream_source_case("cancels"));
}

namespace {
task<void> lookup_into(lab<>::resolver_type& r, bool* finished, dns::status* code,
                       io::cancel_token stop = {}) {
  auto a = co_await r.resolve("www.example", dns::type_a, stop);
  *code = a.code;
  *finished = true;
}
} // namespace

TEST_CASE("dns: one free buffer is enough for a lookup asked again over TCP") {
  tcp_lab t;
  t.scripts[0].truncated = true;
  t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  std::vector<lease> held;
  for (int i = 0; i < 7; ++i)
    held.push_back(t.pool.try_acquire());
  REQUIRE(!held.back().empty());
  auto a = t.resolve(r, "www.example");
  CHECK(a.code == dns::status::ok);
  CHECK_EQ(r.stats().no_buffer, 0u);
  CHECK_EQ(t.scripts[0].tcp_queries, 1u);
}

TEST_CASE("dns: a canceled lookup ends with canceled") {
  lab t;
  t.scripts[0].silent = true;
  auto r = t.make();
  io::cancel_source stop;
  bool finished = false;
  dns::status code{};
  t.n.ex.spawn(lookup_into(r, &finished, &code, stop.token()));
  advance(t, milliseconds(500));
  CHECK(!finished);
  const instant at = t.n.w.now();
  stop.request_cancel();
  REQUIRE(t.n.run_until([&] { return finished; }, seconds(1)));
  CHECK(code == dns::status::canceled);
  CHECK(t.n.w.now() - at < milliseconds(1));
}

TEST_CASE("dns: an empty NOERROR without an SOA from a server that does not recurse, or a "
          "referral, moves to the next server") {
  // RFC 2308 2.2, RFC 1034 5.3.3 (review P9A-3).
  for (int variant = 0; variant < 2; ++variant) {
    lab t(2);
    if (variant == 0)
      t.scripts[0].ra = false; // lame: no recursion, no answer
    else
      t.scripts[0].referral = true; // NS records for the zone, no SOA
    t.scripts[1].answers = {{"www.example", dns::type_a, 60, v4(web)}};
    auto r = t.make();
    auto a = t.resolve(r, "www.example");
    REQUIRE(a.code == dns::status::ok);
    CHECK(a.v4(0) == web);
    CHECK_EQ(t.scripts[1].queries, 1u);
    CHECK_EQ(r.stats().referrals, 1u);
  }
  // From a recursive server, no records and no NS is no data (RFC 2308 2.2, type 3).
  lab t(2);
  t.scripts[1].answers = {{"www.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  CHECK(t.resolve(r, "www.example").code == dns::status::no_data);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns: a failed server and silent ones give server failure; no servers, or a bad name, "
          "fail at once") {
  lab t(2);
  t.scripts[0].rcode = 2;
  t.scripts[1].silent = true;
  auto r = t.make();
  CHECK(t.resolve(r, "www.example").code == dns::status::server_failure);
  CHECK(t.resolve(r, "bad..name").code == dns::status::bad_name);
  CHECK(t.resolve(r, "www.example", dns::type_txt).code == dns::status::bad_name);
  r.set_servers({});
  CHECK(t.resolve(r, "www.example").code == dns::status::no_servers);
}

// --- forged and stray answers ------------------------------------------------------------------

TEST_CASE("dns: answers with another ID, another question or from another port are ignored") {
  lab t;
  t.scripts[0].forge_id = t.scripts[0].forge_question = t.scripts[0].forge_port = true;
  t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  auto a = t.resolve(r, "www.example");
  REQUIRE(a.code == dns::status::ok);
  CHECK(a.v4(0) == web);
  CHECK_EQ(r.stats().ignored, 3u);
  CHECK_EQ(t.scripts[0].queries, 1u);
}

// --- the parser --------------------------------------------------------------------------------
namespace {
std::vector<std::byte> response_with(std::uint16_t id, const char* q, std::uint16_t type,
                                     const std::vector<record_spec>& answers,
                                     std::uint16_t flags = dns::flag_qr) {
  std::vector<std::byte> out(1500);
  dns::writer w(out);
  w.write_header({id, flags, 1, static_cast<std::uint16_t>(answers.size()), 0, 0});
  dns::name qn;
  VTR_ASSERT(qn.assign(q));
  w.write_question(qn, type, dns::class_in);
  for (const auto& r : answers) {
    dns::name o;
    VTR_ASSERT(o.assign(r.owner.c_str()));
    w.write_record(o, r.type, dns::class_in, r.ttl, r.rdata);
  }
  out.resize(w.size());
  return out;
}
dns::name qname(const char* s) {
  dns::name n;
  VTR_ASSERT(n.assign(s));
  return n;
}
} // namespace

TEST_CASE("dns: the parser refuses queries, other IDs, opcodes and questions") {
  const auto q = qname("www.example");
  const auto ok = response_with(7, "www.example", dns::type_a, {});
  CHECK(dns::parse_response(ok, 7, q, dns::type_a).has_value());
  CHECK(!dns::parse_response(ok, 8, q, dns::type_a));
  CHECK(!dns::parse_response(ok, 7, q, dns::type_aaaa));
  CHECK(!dns::parse_response(ok, 7, qname("www.example.org"), dns::type_a));
  CHECK(!dns::parse_response(response_with(7, "www.example", dns::type_a, {}, 0), 7, q,
                             dns::type_a)); // not a response
  CHECK(!dns::parse_response(
      response_with(7, "www.example", dns::type_a, {}, dns::flag_qr | (2u << 11)), 7, q,
      dns::type_a)); // opcode STATUS
}

TEST_CASE("dns: a name of 127 labels, the most there can be, is looked up like any other") {
  std::string longest = "a";
  for (std::size_t i = 1; i < dns::max_labels; ++i)
    longest += ".a";
  REQUIRE(qname(longest.c_str()).size == dns::max_name);
  lab t;
  t.scripts[0].answers = {{longest.c_str(), dns::type_a, 60, v4(web)}};
  auto r = t.make();
  auto a = t.resolve(r, longest.c_str());
  REQUIRE(a.code == dns::status::ok);
  CHECK(a.v4(0) == web);
}

TEST_CASE("dns: a name may have a pointer before each label and the root, and not one more") {
  // At 12 the root, then each time a label and a pointer to what came before it.
  std::vector<std::byte> msg(13);
  const auto pointer_to = [&](std::size_t offset) {
    msg.push_back(static_cast<std::byte>(0xc0 | offset >> 8));
    msg.push_back(static_cast<std::byte>(offset & 0xff));
  };
  std::size_t start = 12;
  for (std::size_t i = 0; i < dns::max_labels; ++i) {
    const std::size_t next = msg.size();
    msg.push_back(std::byte{1});
    msg.push_back(std::byte{'a'});
    pointer_to(start);
    start = next;
  }
  const std::size_t once = msg.size();
  pointer_to(start);
  const std::size_t twice = msg.size();
  pointer_to(once);
  const std::vector<std::byte> exact(msg); // no byte after the last pointer
  dns::name n;
  dns::reader all(exact);
  all.seek(once);
  REQUIRE(all.read_name(n));
  CHECK_EQ(n.size, dns::max_name);
  CHECK_EQ(all.offset(), once + 2);
  dns::reader more(exact);
  more.seek(twice);
  CHECK(!more.read_name(n));
}

TEST_CASE("dns: an address as text is its own answer, with no server asked") {
  lab t;
  auto r = t.make();
  const instant now = t.n.w.now();
  auto four = t.resolve(r, "192.0.2.1");
  REQUIRE(four.code == dns::status::ok);
  CHECK_EQ(four.count, 1u);
  CHECK(four.v4(0) == io::ipv4_address::from_octets(192, 0, 2, 1));
  CHECK(!four.from_cache);
  CHECK(four.expires - now >= seconds(86400));
  CHECK_EQ(four.type, dns::type_a);
  auto six = t.resolve(r, "2001:db8::1", dns::type_aaaa);
  REQUIRE(six.code == dns::status::ok);
  CHECK_EQ(six.count, 1u);
  CHECK(six.v6(0) == *io::parse_ipv6("2001:db8::1"));
  // Of the other type there is none.
  for (auto none : {t.resolve(r, "192.0.2.1", dns::type_aaaa), t.resolve(r, "2001:db8::1")}) {
    CHECK(none.code == dns::status::no_data);
    CHECK_EQ(none.count, 0u);
    CHECK(none.v6(0) == io::ipv6_address{});
  }
  // Without a server too.
  r.set_servers({});
  CHECK(t.resolve(r, "192.0.2.1").code == dns::status::ok);
  CHECK_EQ(r.stats().queries, 0u);
  CHECK_EQ(t.scripts[0].queries, 0u);
}

TEST_CASE("dns: digits that are not an address are a name, and the server is asked") {
  lab t;
  t.scripts[0].answers = {{"192.0.2.256", dns::type_a, 60, v4(web)},
                          {"192.0.2", dns::type_a, 60, v4(web)}};
  auto r = t.make();
  CHECK(t.resolve(r, "192.0.2.256").code == dns::status::ok);
  CHECK(t.resolve(r, "192.0.2").code == dns::status::ok);
  CHECK_EQ(t.scripts[0].queries, 2u);
}

TEST_CASE("dns: an answer asked for before set_servers or flush is given to its lookup and not "
          "kept") {
  for (const bool servers : {true, false}) {
    lab t(2);
    t.scripts[0].answers = {{"www.example", dns::type_a, 60, v4(web)}};
    t.scripts[1].answers = {{"www.example", dns::type_a, 60, v4(web2)}};
    auto r = t.make();
    dns::result first;
    bool finished = false;
    t.n.ex.spawn(t.lookup(r, "www.example", dns::type_a, &first, &finished));
    REQUIRE(t.n.run_until([&] { return t.scripts[0].queries == 1; }, seconds(1)));
    REQUIRE(!finished);
    const auto other = lab<>::at(addr(3), 53);
    if (servers)
      r.set_servers(std::span(&other, 1));
    else
      r.flush();
    REQUIRE(t.n.run_until([&] { return finished; }, seconds(1)));
    REQUIRE(first.code == dns::status::ok);
    CHECK(first.v4(0) == web);
    auto again = t.resolve(r, "www.example");
    REQUIRE(again.code == dns::status::ok);
    CHECK(!again.from_cache);
    CHECK(again.v4(0) == (servers ? web2 : web));
    CHECK(t.resolve(r, "www.example").from_cache); // asked for after it: kept
  }
}

TEST_CASE("dns: an answer with a CNAME loop, or a chain past sixteen links, says server failure") {
  const auto parsed = [](const std::vector<record_spec>& records, const char* host) {
    const auto told = dns::parse_response(response_with(1, host, dns::type_a, records), 1,
                                          qname(host), dns::type_a);
    REQUIRE(told.has_value()); // it is an answer to this question, if of no use
    return *told;
  };
  const auto loop = parsed({{"a.example", dns::type_cname, 60, wire_name("b.example")},
                            {"b.example", dns::type_cname, 60, wire_name("a.example")}},
                           "a.example");
  CHECK(loop.code == dns::rcode::server_failure);
  CHECK_EQ(loop.count, 0u);
  std::vector<std::string> names;
  for (char first = 'a'; first <= 'r'; ++first)
    names.push_back(first + std::string(".example"));
  std::vector<record_spec> chain;
  for (std::size_t i = 0; i + 1 < names.size(); ++i)
    chain.push_back({names[i].c_str(), dns::type_cname, 60, wire_name(names[i + 1].c_str())});
  chain.push_back({names.back().c_str(), dns::type_a, 60, v4(web)});
  const auto seventeen = parsed(chain, "a.example");
  CHECK(seventeen.code == dns::rcode::server_failure);
  CHECK_EQ(seventeen.count, 0u);
  const auto sixteen = parsed(chain, "b.example");
  CHECK(sixteen.code == dns::rcode::no_error);
  CHECK_EQ(sixteen.count, 1u);
}

TEST_CASE("dns: a name that is its own CNAME fails at once, over UDP and over TCP, and is asked of "
          "the next server") {
  const std::vector<record_spec> loop{
      {"www.example", dns::type_cname, 60, wire_name("www.example")}};
  const auto asked = [&](auto t, std::size_t servers) {
    t->scripts[0].answers = loop;
    if (servers == 2)
      t->scripts[1].answers = {{"www.example", dns::type_a, 60, v4(web)}};
    auto r = t->make();
    const instant before = t->n.w.now();
    const auto found = t->resolve(r, "www.example");
    CHECK(t->n.w.now() - before < seconds(1)); // and not when the wait of 2 s is over
    CHECK_EQ(t->scripts[0].queries, 1u);
    return found.code;
  };
  CHECK(asked(std::make_unique<lab<>>(1), 1) == dns::status::server_failure);
  CHECK(asked(std::make_unique<lab<>>(2), 2) == dns::status::ok);
  auto over_tcp = std::make_unique<tcp_lab>();
  over_tcp->scripts[0].truncated = true;
  CHECK(asked(std::move(over_tcp), 1) == dns::status::server_failure);
}

TEST_CASE("dns: more than four addresses are dropped, and those of a wrong length skipped") {
  const auto q = qname("a.example");
  std::vector<record_spec> many;
  for (std::uint8_t i = 1; i <= 6; ++i)
    many.push_back({"a.example", dns::type_a, 60, v4(addr(i))});
  auto r = dns::parse_response(response_with(1, "a.example", dns::type_a, many), 1, q, dns::type_a);
  REQUIRE(r.has_value());
  CHECK_EQ(r->count, dns::max_addresses);
  CHECK_EQ(r->dropped, 2u);
  // An address of the wrong length, short or long, is skipped.
  auto bad = dns::parse_response(
      response_with(1, "a.example", dns::type_a, {{"a.example", dns::type_a, 60, {std::byte{1}}}}),
      1, q, dns::type_a);
  REQUIRE(bad.has_value());
  CHECK_EQ(bad->count, 0u);
  auto long_rr = dns::parse_response(
      response_with(1, "a.example", dns::type_a,
                    {{"a.example", dns::type_a, 60, std::vector<std::byte>(5, std::byte{1})}}),
      1, q, dns::type_a);
  REQUIRE(long_rr.has_value());
  CHECK_EQ(long_rr->count, 0u);
}

namespace {
struct raw_record {
  const char* owner;
  std::uint16_t type, rclass;
  std::vector<std::byte> rdata;
};
// A response with every count and class as given (review P9A-16's surviving mutations).
std::vector<std::byte> raw_response(std::uint16_t questions, std::uint16_t qclass,
                                    const std::vector<raw_record>& answers,
                                    const std::vector<raw_record>& authority = {},
                                    std::uint16_t flags = dns::flag_qr) {
  std::vector<std::byte> out(1500);
  dns::writer w(out);
  w.write_header({1, flags, questions, static_cast<std::uint16_t>(answers.size()),
                  static_cast<std::uint16_t>(authority.size()), 0});
  for (std::uint16_t i = 0; i < questions; ++i)
    w.write_question(qname("www.example"), dns::type_a, qclass);
  for (const auto* section : {&answers, &authority})
    for (const auto& r : *section)
      w.write_record(qname(r.owner), r.type, r.rclass, 60, r.rdata);
  VTR_ASSERT(w.ok());
  out.resize(w.size());
  return out;
}
} // namespace

TEST_CASE("dns: the parser refuses a response with other than one question, or a question of "
          "another class") {
  const auto q = qname("www.example");
  CHECK(dns::parse_response(raw_response(1, dns::class_in, {}), 1, q, dns::type_a).has_value());
  CHECK(!dns::parse_response(raw_response(2, dns::class_in, {}), 1, q, dns::type_a));
  CHECK(!dns::parse_response(raw_response(0, dns::class_in, {}), 1, q, dns::type_a));
  CHECK(!dns::parse_response(raw_response(1, 3 /* CH */, {}), 1, q, dns::type_a));
}

TEST_CASE("dns: a CNAME of another class is not followed, and one whose target runs past its "
          "RDATA is refused") {
  const auto q = qname("www.example");
  // Another class: the chain stays at the question's name.
  auto r = dns::parse_response(
      raw_response(1, dns::class_in,
                   {{"www.example", dns::type_cname, 3, wire_name("other.example")},
                    {"www.example", dns::type_a, dns::class_in, v4(web)},
                    {"other.example", dns::type_a, dns::class_in, v4(addr(99))}}),
      1, q, dns::type_a);
  REQUIRE(r.has_value());
  REQUIRE(r->count == 1u);
  CHECK(load_be32(r->addresses[0].data()) == web.value);
  // RDATA "\x03web" (4 bytes, no end): read as a name it runs into the next record's owner
  // ("example"), so it would say web.example.
  const std::byte cut[] = {std::byte{3}, std::byte{'w'}, std::byte{'e'}, std::byte{'b'}};
  CHECK(!dns::parse_response(
      raw_response(
          1, dns::class_in,
          {{"www.example", dns::type_cname, dns::class_in, {std::begin(cut), std::end(cut)}},
           {"example", dns::type_a, dns::class_in, v4(addr(98))},
           {"web.example", dns::type_a, dns::class_in, v4(web)}}),
      1, q, dns::type_a));
}

TEST_CASE("dns: an SOA shorter than its fixed fields gives no negative TTL") {
  const auto q = qname("www.example");
  auto r = dns::parse_response(raw_response(1, dns::class_in, {},
                                            {{"example", dns::type_soa, dns::class_in,
                                              std::vector<std::byte>(21, std::byte{1})}},
                                            dns::flag_qr | 3 /* NXDOMAIN */),
                               1, q, dns::type_a);
  REQUIRE(r.has_value());
  CHECK(r->code == dns::rcode::name_error);
  CHECK(!r->negative_ttl.has_value());
  // 22 bytes (two root names and five values) is the least an SOA can be.
  std::vector<std::byte> least(22, std::byte{0});
  least[21] = std::byte{9}; // MINIMUM 9
  auto s = dns::parse_response(raw_response(1, dns::class_in, {},
                                            {{"example", dns::type_soa, dns::class_in, least}},
                                            dns::flag_qr | 3),
                               1, q, dns::type_a);
  REQUIRE(s.has_value());
  REQUIRE(s->negative_ttl.has_value());
  CHECK_EQ(*s->negative_ttl, 9u);
}

TEST_CASE("dns: NS records without an SOA make an empty NOERROR a referral; with an SOA it is "
          "no data") {
  const auto q = qname("www.example");
  auto ref = dns::parse_response(
      raw_response(1, dns::class_in, {},
                   {{"example", dns::type_ns, dns::class_in, wire_name("ns.example")}}),
      1, q, dns::type_a);
  REQUIRE(ref.has_value());
  CHECK(ref->referral);
  std::vector<std::byte> soa(22, std::byte{0});
  auto nodata = dns::parse_response(
      raw_response(1, dns::class_in, {},
                   {{"example", dns::type_ns, dns::class_in, wire_name("ns.example")},
                    {"example", dns::type_soa, dns::class_in, soa}}),
      1, q, dns::type_a);
  REQUIRE(nodata.has_value());
  CHECK(!nodata->referral);
  CHECK(nodata->negative_ttl.has_value());
}
