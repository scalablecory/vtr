// The mDNS responder over the native stack on a simulated segment, with querier hosts.
#include "sim_network.hpp"

#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
using responder_type = mdns::responder<net::udp_socket, exec::executor>;

struct responder_host {
  responder_host(sim_network& n, net::stack& st, const char* name) : stack(&st) {
    auto s = st.udp_bind(mdns::port);
    VTR_ASSERT(s.has_value());
    sock = std::move(*s);
    st.join_group(mdns::group);
    mdns::config c{.seed = random::key{0x6d64, reinterpret_cast<std::uintptr_t>(&st)}};
    c.hostname = name;
    r.emplace(sock, n.ex, pool, &net::interface_address, &st, c);
  }
  net::stack* stack;
  net::udp_socket sock;
  fixed_buffer_pool<2048, 16> pool;
  std::optional<responder_type> r;
};

task<void> run_responder(responder_type& r, io::cancel_token t) { co_await r.run(t); }

struct answer {
  bool got = false;
  std::uint16_t id = 0;
  std::uint16_t qdcount = 0;
  std::uint32_t ttl = 0;
  std::uint16_t rclass = 0;
  io::ipv4_address address{};
  io::ipv4_endpoint from{};
  io::ipv4_address to{};
};

// Sends a query for `name` from `sock` to `to`; waits up to `wait` for an answer about it.
task<void> query(sim_network& n, net::udp_socket& sock, const char* name, io::ipv4_endpoint to,
                 std::uint16_t id, std::uint16_t qclass, answer* out,
                 duration wait = milliseconds(500), bool known_answer = false,
                 io::ipv4_address known = {}) {
  fixed_buffer_pool<2048, 4> pool;
  dns::name qn;
  qn.assign(name);
  auto l = pool.try_acquire();
  dns::writer w(l.spare());
  w.write_header({id, 0, 1, static_cast<std::uint16_t>(known_answer ? 1 : 0), 0, 0});
  w.write_question(qn, dns::type_a, qclass);
  if (known_answer) {
    std::byte rd[4];
    store_be32(rd, known.value);
    w.write_record(qn, dns::type_a, dns::class_in, 120, rd);
  }
  l.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await sock.send_to(std::move(l), to);
  const instant end = n.ex.now() + wait;
  while (n.ex.now() < end) {
    io::cancel_source src;
    exec::executor::deadline dl(n.ex, src, end);
    auto c = co_await sock.receive_from(pool.try_acquire(), src.token());
    if (!c.status)
      co_return;
    dns::reader r(c.buffer.bytes());
    auto h = r.read_header();
    if (!h || !h->is_response())
      continue;
    for (unsigned i = 0; i < h->qdcount; ++i) {
      dns::reader::question q;
      r.read_question(q);
    }
    for (unsigned i = 0; i < h->ancount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (rr.type == dns::type_a && equal(rr.rname, qn) && rr.rdata.size() == 4) {
        *out = {true,
                h->id,
                h->qdcount,
                rr.ttl,
                rr.rclass,
                {load_be32(rr.rdata.data())},
                c.status->source,
                c.status->destination};
        co_return;
      }
    }
  }
}

struct net3 {
  explicit net3(std::uint64_t seed = 1) : n(seed) {
    n.add_host(2);
    n.add_host(3);
    n.add_host(4);
  }
  sim_network n;
  io::cancel_source stop;
};
} // namespace

namespace {
task<void> basic(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr");
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  // Querier on 5353 (multicast member) sees the announcements.
  auto& qs = t.n.hosts[1]->net;
  auto mc = qs.udp_bind(mdns::port);
  qs.join_group(mdns::group);
  answer ann;
  co_await query(t.n, *mc, "nobody.local", {mdns::group, mdns::port}, 0, dns::class_in, &ann,
                 milliseconds(1));
  answer first;
  co_await query(t.n, *mc, "unrelated.local", {mdns::group, mdns::port}, 0, dns::class_in, &first,
                 seconds(3));
  co_await t.n.ex.sleep_for(seconds(3));
  if (a.r->current() != mdns::state::serving || a.r->stats().probes != 3 ||
      a.r->stats().announcements != 2)
    co_return;
  // Legacy unicast from an ephemeral port: unicast reply echoing id and question, TTL <= 10.
  auto legacy = qs.udp_bind(0);
  answer l;
  co_await query(t.n, *legacy, "vtr.local", {mdns::group, mdns::port}, 0x4242, dns::class_in, &l);
  if (!l.got || l.id != 0x4242 || l.qdcount != 1 || l.ttl > 10 || l.address != addr(2) ||
      l.to.is_multicast() || (l.rclass & mdns::cache_flush))
    co_return;
  // Also a plain unicast query to the host's address on 5353 (dig @host -p 5353).
  answer u;
  co_await query(t.n, *legacy, "VTR.local", {addr(2), mdns::port}, 7, dns::class_in, &u);
  if (!u.got || u.address != addr(2))
    co_return;
  // Multicast query: multicast response with cache-flush, TTL 120.
  co_await t.n.ex.sleep_for(seconds(2));
  answer m;
  co_await query(t.n, *mc, "vtr.local", {mdns::group, mdns::port}, 0, dns::class_in, &m);
  if (!m.got || !m.to.is_multicast() || m.ttl != 120 || !(m.rclass & mdns::cache_flush))
    co_return;
  // Within a second: rate limited. Then with a known answer: suppressed.
  answer again;
  co_await query(t.n, *mc, "vtr.local", {mdns::group, mdns::port}, 0, dns::class_in, &again,
                 milliseconds(300));
  if (again.got || a.r->stats().rate_limited != 1)
    co_return;
  co_await t.n.ex.sleep_for(seconds(2));
  answer ka;
  co_await query(t.n, *mc, "vtr.local", {mdns::group, mdns::port}, 0, dns::class_in, &ka,
                 milliseconds(300), true, addr(2));
  if (ka.got || a.r->stats().suppressed != 1)
    co_return;
  // QU question: unicast response to the querier's port 5353.
  answer qu;
  co_await query(t.n, *mc, "vtr.local", {mdns::group, mdns::port}, 0,
                 dns::class_in | mdns::unicast_response, &qu);
  if (!qu.got || qu.to.is_multicast())
    co_return;
  *ok = true;
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("mdns: probes, announces and answers multicast, QU and legacy unicast queries") {
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(basic(t, &ok), seconds(60)));
  CHECK(ok);
}

namespace {
task<void> conflict(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr"); // 10.0.0.2
  responder_host c(t.n, t.n.hosts[2]->net, "vtr"); // 10.0.0.4: wins the tie-break
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  t.n.ex.spawn(run_responder(*c.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(8));
  auto legacy = t.n.hosts[1]->net.udp_bind(0);
  answer x, y;
  co_await query(t.n, *legacy, "vtr.local", {mdns::group, mdns::port}, 1, dns::class_in, &x);
  co_await query(t.n, *legacy, "vtr-2.local", {mdns::group, mdns::port}, 2, dns::class_in, &y);
  *ok = x.got && x.address == addr(4) && y.got && y.address == addr(2) &&
        a.r->stats().conflicts >= 1 && std::strcmp(a.r->hostname(), "vtr-2") == 0 &&
        std::strcmp(c.r->hostname(), "vtr") == 0;
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("mdns: simultaneous probes for one name resolve by renaming the loser") {
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(conflict(t, &ok), seconds(60)));
  CHECK(ok);
}

namespace {
task<void> late_address(net3& t, bool* ok) {
  auto& st = t.n.hosts[0]->net;
  st.configure({});
  responder_host a(t.n, st, "late");
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(3));
  const bool waited = a.r->current() == mdns::state::waiting_address && a.r->stats().probes == 0;
  st.configure({addr(9), 24, {}});
  co_await t.n.ex.sleep_for(seconds(5));
  auto legacy = t.n.hosts[1]->net.udp_bind(0);
  answer x;
  co_await query(t.n, *legacy, "late.local", {mdns::group, mdns::port}, 1, dns::class_in, &x);
  *ok = waited && x.got && x.address == addr(9);
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("mdns: waits for an address, then probes and answers with it") {
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(late_address(t, &ok), seconds(60)));
  CHECK(ok);
}

TEST_CASE("mdns: DNS codec handles compression and rejects pointer loops") {
  // "a.local" at 12, then a name "x" + pointer to 12.
  std::byte msg[64]{};
  dns::writer w(msg);
  w.write_header({0, 0, 2, 0, 0, 0});
  dns::name a;
  a.assign("a.local");
  w.write_question(a, 1, 1);
  const std::uint8_t tail[] = {1, 'x', 0xc0, 12, 0, 1, 0, 1};
  w.bytes(std::as_bytes(std::span(tail)));
  dns::reader r(std::span(msg, w.size()));
  r.read_header();
  dns::reader::question q1, q2;
  REQUIRE(r.read_question(q1));
  REQUIRE(r.read_question(q2));
  dns::name want;
  want.assign("x.a.local");
  CHECK(equal(q2.qname, want));
  // Self-referencing pointer.
  std::byte bad[20]{};
  store_be16(bad + 4, 1);
  bad[12] = std::byte{0xc0};
  bad[13] = std::byte{12};
  dns::reader rb(bad);
  rb.read_header();
  dns::reader::question q3;
  CHECK(!rb.read_question(q3));
}

// The generator seed has no default: forgetting it does not compile.
static_assert(!std::is_default_constructible_v<vtr::mdns::config>);
