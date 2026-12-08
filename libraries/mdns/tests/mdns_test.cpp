// The mDNS responder over the native stack on a simulated segment, with querier hosts.
#include "sim_network.hpp"

#include <cstring>
#include <string>
#include <vector>
#include <vtr/io/testing/failing.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/testing/testing.hpp>

#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
using responder_type = mdns::responder<net::udp_socket, exec::executor>;

struct responder_host {
  responder_host(sim_network& n, net::stack& st, const char* name, frame_resource* frames = nullptr)
      : stack(&st) {
    auto s = st.udp_bind(mdns::port);
    VTR_ASSERT(s.has_value());
    sock = std::move(*s);
    st.join_group(mdns::group);
    mdns::config c{.seed = random::key{0x6d64, reinterpret_cast<std::uintptr_t>(&st)}};
    c.hostname = name;
    c.on_link = &net::interface_on_link;
    c.frames = frames;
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
task<void> basic(net3& t, bool* ok, frame_resource* frames) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr", frames);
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
  // The responder's frames come from config::frames: all of them, none left behind.
  frame_pool_set<fixed_frame_pool<512, 8>, fixed_frame_pool<2048, 8>, fixed_frame_pool<16384, 2>>
      frames; // the large class for Clang -O2, which merges callee frames (HALO)
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(basic(t, &ok, &frames), seconds(60)));
  CHECK(ok);
  CHECK(frames.allocations() > 0);
  CHECK_EQ(frames.fallbacks(), 0u);
  CHECK_EQ(frames.in_use(), 0u);
}

namespace {
struct state_log {
  std::vector<mdns::state> seen;
  void state_changed(mdns::state s, const char*) noexcept { seen.push_back(s); }
};
struct logging_observer {
  state_log* log;
  void state_changed(mdns::state s, const char* name) noexcept { log->state_changed(s, name); }
};
using observed_responder = mdns::responder<net::udp_socket, exec::executor, logging_observer>;

task<void> run_observed(observed_responder& r, io::cancel_token t) { co_await r.run(t); }

task<void> event_driven(sim_network& n, state_log* log, std::uint64_t* idle_timers, bool* ok) {
  io::cancel_source stop;
  net::stack& st = n.hosts[0]->net; // unconfigured; the base, as the void* context expects
  auto sock = st.udp_bind(mdns::port);
  st.join_group(mdns::group);
  fixed_buffer_pool<2048, 16> pool;
  mdns::config c{.seed = random::key{1, 2}};
  c.address_poll = duration::zero(); // the composition reports changes
  observed_responder r(*sock, n.ex, pool, &net::interface_address, &st, c, logging_observer{log});
  n.ex.spawn(run_observed(r, stop.token()));
  co_await n.ex.sleep_for(seconds(5));
  const bool waited = r.current() == mdns::state::waiting_address && log->seen.empty();
  // The address arrives; without address_changed() it would not be seen (no polling).
  st.configure({addr(7), 24, {}});
  co_await n.ex.sleep_for(seconds(5));
  const bool not_polled = r.current() == mdns::state::waiting_address;
  r.address_changed();
  co_await n.ex.sleep_for(milliseconds(1));
  const bool woke = r.current() == mdns::state::probing;
  co_await n.ex.sleep_for(seconds(15)); // probes, announcements, IGMP reports: then idle
  const bool serving = r.current() == mdns::state::serving;
  const auto before = n.ex.stats().timers_fired;
  co_await n.ex.sleep_for(seconds(30));
  *idle_timers = n.ex.stats().timers_fired - before - 1; // minus this sleep's own timer
  *ok = waited && not_polled && woke && serving;
  if (!*ok)
    std::printf("event_driven: waited %d not_polled %d woke %d serving %d\n", waited, not_polled,
                woke, serving);
  stop.request_cancel();
  co_await n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("mdns: with address_poll zero an idle responder takes no timer wakeups") {
  // The responder read the address every second whatever happened, so an idle image
  // woke once a second for it. Now the composition calls address_changed() instead.
  sim_network n(1);
  n.add_host(2, false);
  state_log log;
  std::uint64_t idle_timers = ~0ull;
  bool ok = false;
  REQUIRE(n.run(event_driven(n, &log, &idle_timers, &ok), seconds(120)));
  CHECK(ok);
  CHECK_EQ(idle_timers, 0u);
  // The observer saw every transition, in order.
  REQUIRE(log.seen.size() == 3u);
  CHECK(log.seen[0] == mdns::state::probing);
  CHECK(log.seen[1] == mdns::state::announcing);
  CHECK(log.seen[2] == mdns::state::serving);
}

namespace {
task<void> qu_freshness(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr");
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4)); // probed and announced
  auto& qs = t.n.hosts[1]->net;          // bound after the announcements: none queued on it
  auto mc = qs.udp_bind(mdns::port);
  qs.join_group(mdns::group);
  const std::uint16_t qu_class = dns::class_in | mdns::unicast_response;
  // Announced 4 s ago (within TTL/4 = 30 s): unicast.
  answer fresh;
  co_await query(t.n, *mc, "vtr.local", {mdns::group, mdns::port}, 0, qu_class, &fresh);
  const bool step1 = fresh.got && !fresh.to.is_multicast();
  // Nothing multicast for 35 s: the answer is multicast so every cache is refreshed.
  co_await t.n.ex.sleep_for(seconds(35));
  const auto mcast_before = a.r->stats().answered_multicast;
  answer stale;
  co_await query(t.n, *mc, "vtr.local", {mdns::group, mdns::port}, 0, qu_class, &stale);
  const bool step2 =
      stale.got && stale.to.is_multicast() && a.r->stats().answered_multicast == mcast_before + 1;
  // That multicast makes the record fresh again: the next QU question is unicast.
  co_await t.n.ex.sleep_for(seconds(2));
  answer again;
  co_await query(t.n, *mc, "vtr.local", {mdns::group, mdns::port}, 0, qu_class, &again);
  const bool step3 = again.got && !again.to.is_multicast();
  *ok = step1 && step2 && step3;
  if (!*ok)
    std::printf("qu: fresh %d stale %d again %d\n", step1, step2, step3);
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("mdns: QU questions are multicast when the record was not multicast in TTL/4") {
  // RFC 6762 5.4: every QU question was answered by unicast, so caches on the link that
  // had not seen the record for a long time were never refreshed.
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(qu_freshness(t, &ok), seconds(120)));
  CHECK(ok);
}

namespace {
// IP TTLs of the UDP datagrams from `from`:5353 seen on the segment (a hub: this port
// sees every frame), split by unicast and multicast destination.
struct ttl_log {
  std::vector<std::uint8_t> unicast, multicast;
};
task<void> sniff(sim::packet_port& p, io::ipv4_address from, ttl_log* log, io::cancel_token t) {
  fixed_buffer_pool<2048, 4> pool;
  for (;;) {
    auto c = co_await p.receive(pool.try_acquire(), t);
    if (!c.status)
      co_return;
    auto f = c.buffer.bytes();
    if (f.size() < 14 + 20 + 8 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<int>(f[23]) != ip::proto::udp || load_be32(f.data() + 26) != from.value ||
        load_be16(f.data() + 34) != mdns::port)
      continue;
    const auto ttl = std::to_integer<std::uint8_t>(f[22]);
    const io::ipv4_address dst{load_be32(f.data() + 30)};
    (dst.is_multicast() ? log->multicast : log->unicast).push_back(ttl);
  }
}

task<void> wire_ttl(net3& t, sim::packet_port& sniffer, ttl_log* log, bool* ok) {
  io::cancel_source sniff_stop;
  t.n.ex.spawn(sniff(sniffer, addr(2), log, sniff_stop.token()));
  responder_host a(t.n, t.n.hosts[0]->net, "vtr");
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4)); // probes and announcements: multicast
  auto& qs = t.n.hosts[1]->net;
  auto legacy = qs.udp_bind(0);
  answer l, u;
  co_await query(t.n, *legacy, "vtr.local", {mdns::group, mdns::port}, 1, dns::class_in, &l);
  co_await query(t.n, *legacy, "vtr.local", {addr(2), mdns::port}, 2, dns::class_in, &u);
  *ok = l.got && u.got;
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
  sniff_stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("mdns: everything the responder sends has IP TTL 255 (RFC 6762 11)") {
  // Unicast replies (legacy unicast, direct queries) left with the stack's default TTL 64,
  // so a receiver checking for 255 would drop them as off-link.
  net3 t;
  sim::packet_port sniffer(t.n.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0x99}});
  ttl_log log;
  bool ok = false;
  REQUIRE(t.n.run(wire_ttl(t, sniffer, &log, &ok), seconds(30)));
  CHECK(ok);
  CHECK(log.multicast.size() >= 5u); // three probes, two announcements
  CHECK(log.unicast.size() >= 2u);   // the two unicast replies
  for (auto ttl : log.multicast)
    CHECK_EQ(ttl, 255);
  for (auto ttl : log.unicast)
    CHECK_EQ(ttl, 255);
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

namespace {
struct seen_record {
  dns::name rname;
  std::uint16_t type = 0;
  std::uint32_t ttl = 0;
  io::ipv4_address address{}; // for A records
  std::size_t rdlength = 0;
  bool additional = false;
};

// Collects every record arriving on `sock` until `stop`.
task<void> collect(net::udp_socket& sock, std::vector<seen_record>* out, io::cancel_token stop) {
  fixed_buffer_pool<2048, 4> pool;
  while (!stop.requested()) {
    auto c = co_await sock.receive_from(pool.try_acquire(), stop);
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
    const unsigned n = h->ancount + h->nscount + h->arcount;
    for (unsigned i = 0; i < n; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      seen_record s{rr.rname, rr.type, rr.ttl, {}, rr.rdata.size(), i >= h->ancount + h->nscount};
      if (rr.type == dns::type_a && rr.rdata.size() == 4)
        s.address = {load_be32(rr.rdata.data())};
      out->push_back(s);
    }
  }
}

std::size_t count(const std::vector<seen_record>& v, const char* name, std::uint16_t type,
                  bool zero_ttl) {
  dns::name n;
  n.assign(name);
  std::size_t k = 0;
  for (auto& s : v)
    if (equal(s.rname, n) && s.type == type && (s.ttl == 0) == zero_ttl)
      ++k;
  return k;
}

// Sends one query (any type) or one unsolicited response claiming `name` for `a`.
task<void> send_dns(net::udp_socket& sock, const char* name, std::uint16_t type, bool response,
                    io::ipv4_address a = {}, std::uint32_t ttl = 120) {
  fixed_buffer_pool<2048, 2> pool;
  dns::name qn;
  qn.assign(name);
  auto l = pool.try_acquire();
  dns::writer w(l.spare());
  if (response) {
    std::byte rd[4];
    store_be32(rd, a.value);
    w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, 0});
    w.write_record(qn, dns::type_a, dns::class_in | mdns::cache_flush, ttl, rd);
  } else {
    w.write_header({0, 0, 1, 0, 0, 0});
    w.write_question(qn, type, dns::class_in);
  }
  l.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await sock.send_to(std::move(l), {mdns::group, mdns::port});
}

task<void> nsec_and_goodbye(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr");
  io::cancel_source rstop;
  t.n.ex.spawn(run_responder(*a.r, rstop.token()));
  auto& qs = t.n.hosts[1]->net;
  auto mc = qs.udp_bind(mdns::port);
  qs.join_group(mdns::group);
  std::vector<seen_record> seen;
  t.n.ex.spawn(collect(*mc, &seen, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4));
  const bool served = a.r->current() == mdns::state::serving;
  // AAAA: we have none, so an NSEC saying only A exists.
  co_await send_dns(*mc, "vtr.local", dns::type_aaaa, false);
  co_await t.n.ex.sleep_for(milliseconds(100));
  const std::size_t nsec = count(seen, "vtr.local", dns::type_nsec, false);
  // A query: the A record, with NSEC as additional data.
  co_await send_dns(*mc, "vtr.local", dns::type_a, false);
  co_await t.n.ex.sleep_for(milliseconds(100));
  bool nsec_additional = false;
  for (auto& s : seen)
    nsec_additional |= s.type == dns::type_nsec && s.additional;
  // Stop: a goodbye for the announced record.
  rstop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(100));
  const std::size_t bye = count(seen, "vtr.local", dns::type_a, true);
  *ok = served && nsec == 1 && nsec_additional && bye == 1 && a.r->stats().goodbyes == 1 &&
        a.r->stats().nsec_answers == 1;
  if (!*ok)
    std::fprintf(stderr, "served %d nsec %zu additional %d bye %zu\n", served, nsec,
                 nsec_additional, bye);
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

// After probing, a conflicting response sends the name back to probing; nobody defends
// it, so the name is kept. A second host that later probes the same name is defended
// against and renames.
task<void> after_probing(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr"); // 10.0.0.2
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4));
  // A response from a port other than 5353 is ignored (RFC 6762 6).
  auto stray = t.n.hosts[1]->net.udp_bind(0);
  co_await send_dns(*stray, "vtr.local", 0, true, addr(3));
  co_await t.n.ex.sleep_for(milliseconds(50));
  const bool stray_ignored = a.r->current() == mdns::state::serving && a.r->stats().ignored == 1;
  auto rogue = t.n.hosts[1]->net.udp_bind(mdns::port);
  co_await send_dns(*rogue, "vtr.local", 0, true, addr(3));
  co_await t.n.ex.sleep_for(milliseconds(50));
  const bool reprobing = stray_ignored && a.r->current() == mdns::state::probing;
  co_await t.n.ex.sleep_for(seconds(4));
  const bool kept = a.r->current() == mdns::state::serving &&
                    std::strcmp(a.r->hostname(), "vtr") == 0 && a.r->stats().reprobes == 1;
  // A goodbye from someone else is no conflict.
  co_await send_dns(*rogue, "vtr.local", 0, true, addr(3), 0);
  co_await t.n.ex.sleep_for(milliseconds(50));
  const bool ignored_goodbye = a.r->current() == mdns::state::serving;
  responder_host late(t.n, t.n.hosts[2]->net, "vtr"); // 10.0.0.4 would win a tie-break
  t.n.ex.spawn(run_responder(*late.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(6));
  *ok = reprobing && kept && ignored_goodbye && std::strcmp(a.r->hostname(), "vtr") == 0 &&
        std::strcmp(late.r->hostname(), "vtr-2") == 0 && late.r->current() == mdns::state::serving;
  if (!*ok)
    std::fprintf(stderr, "reprobing %d kept %d goodbye %d a=%s late=%s\n", reprobing, kept,
                 ignored_goodbye, a.r->hostname(), late.r->hostname());
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

// Sends a message with the given header flags: a question for `name` (unless `qd` is 0)
// and, if `known` is set, our A record as a known answer (or as a response's answer).
task<void> send_raw(net::udp_socket& sock, io::ipv4_endpoint to, std::uint16_t flags,
                    std::uint16_t qd, const char* name, io::ipv4_address known = {},
                    std::uint32_t ttl = 120, std::uint16_t qclass = dns::class_in) {
  fixed_buffer_pool<2048, 2> pool;
  dns::name qn;
  qn.assign(name);
  auto l = pool.try_acquire();
  dns::writer w(l.spare());
  w.write_header({0, flags, qd, static_cast<std::uint16_t>(known.is_any() ? 0 : 1), 0, 0});
  if (qd)
    w.write_question(qn, dns::type_a, qclass);
  if (!known.is_any()) {
    std::byte rd[4];
    store_be32(rd, known.value);
    w.write_record(qn, dns::type_a, dns::class_in, ttl, rd);
  }
  l.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await sock.send_to(std::move(l), to);
}

// RFC 6762 18.11 (RCODE), 7.2 (truncated known-answer lists), 6.6 (TTL refresh) and 11
// (unicast only from the local subnet).
task<void> message_rules(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr"); // 10.0.0.2
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4));
  auto& st = a.r->stats();
  auto q = t.n.hosts[1]->net.udp_bind(mdns::port);
  const io::ipv4_endpoint g{mdns::group, mdns::port};
  bool steps[7]{};
  // A query with a nonzero RCODE is ignored.
  co_await send_raw(*q, g, 0x0003, 1, "vtr.local");
  co_await t.n.ex.sleep_for(milliseconds(50));
  steps[0] = st.ignored == 1 && st.answered_multicast == 0;
  // A truncated query is answered after 400-500 ms, not at once.
  co_await t.n.ex.sleep_for(seconds(1));
  co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
  co_await t.n.ex.sleep_for(milliseconds(300));
  const bool waited = st.deferred == 1 && st.answered_multicast == 0;
  co_await t.n.ex.sleep_for(milliseconds(300));
  steps[1] = waited && st.answered_multicast == 1;
  // ... unless the continuation lists our answer as known.
  co_await t.n.ex.sleep_for(seconds(1));
  co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
  co_await t.n.ex.sleep_for(milliseconds(100));
  co_await send_raw(*q, g, 0, 0, "vtr.local", addr(2));
  co_await t.n.ex.sleep_for(milliseconds(700));
  steps[2] = st.answered_multicast == 1 && st.suppressed == 1;
  // Our record from another responder with under half its TTL is announced again.
  co_await send_raw(*q, g, dns::flag_qr | dns::flag_aa, 0, "vtr.local", addr(2), 30);
  co_await t.n.ex.sleep_for(milliseconds(50));
  steps[3] = st.refreshed == 1 && st.answered_multicast == 2;
  // A unicast query from off the subnet is ignored.
  t.n.hosts[2]->net.configure({io::ipv4_address::from_octets(192, 168, 5, 5), 24, addr(2)});
  auto off = t.n.hosts[2]->net.udp_bind(0);
  const auto ignored = st.ignored;
  co_await send_raw(*off, {addr(2), mdns::port}, 0, 1, "vtr.local");
  co_await t.n.ex.sleep_for(milliseconds(200));
  steps[4] = st.ignored == ignored + 1 && st.legacy_unicast == 0;
  // Two truncated queries in one wait merge into one planned answer.
  co_await t.n.ex.sleep_for(seconds(2));
  const auto multicast = st.answered_multicast, deferred = st.deferred;
  co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
  co_await t.n.ex.sleep_for(milliseconds(100));
  co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
  co_await t.n.ex.sleep_for(milliseconds(700));
  steps[5] = st.deferred == deferred + 2 && st.answered_multicast == multicast + 1;
  // A truncated QU question is answered by unicast, after the same wait.
  co_await t.n.ex.sleep_for(seconds(2));
  const auto unicast = st.answered_unicast;
  co_await send_raw(*q, g, 0x0200, 1, "vtr.local", {}, 120, dns::class_in | 0x8000);
  co_await t.n.ex.sleep_for(milliseconds(300));
  const bool held = st.answered_unicast == unicast;
  co_await t.n.ex.sleep_for(milliseconds(300));
  steps[6] = held && st.answered_unicast == unicast + 1;
  *ok = steps[0] && steps[1] && steps[2] && steps[3] && steps[4] && steps[5] && steps[6];
  if (!*ok)
    std::fprintf(stderr, "steps %d %d %d %d %d %d %d\n", steps[0], steps[1], steps[2], steps[3],
                 steps[4], steps[5], steps[6]);
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

task<void> three_way(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr");
  responder_host b(t.n, t.n.hosts[1]->net, "vtr");
  responder_host c(t.n, t.n.hosts[2]->net, "vtr");
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  t.n.ex.spawn(run_responder(*b.r, t.stop.token()));
  t.n.ex.spawn(run_responder(*c.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(15));
  const char* names[] = {a.r->hostname(), b.r->hostname(), c.r->hostname()};
  bool distinct = std::strcmp(names[0], names[1]) != 0 && std::strcmp(names[0], names[2]) != 0 &&
                  std::strcmp(names[1], names[2]) != 0;
  bool serving = a.r->current() == mdns::state::serving && b.r->current() == mdns::state::serving &&
                 c.r->current() == mdns::state::serving;
  *ok = distinct && serving && std::strcmp(c.r->hostname(), "vtr") == 0;
  if (!*ok)
    std::fprintf(stderr, "names %s %s %s serving %d\n", names[0], names[1], names[2], serving);
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("mdns: NSEC for missing types, NSEC as additional data, goodbye on stop") {
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(nsec_and_goodbye(t, &ok), seconds(60)));
  CHECK(ok);
}

TEST_CASE("mdns: conflicts after probing re-probe; a late prober is defended against") {
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(after_probing(t, &ok), seconds(60)));
  CHECK(ok);
}

TEST_CASE("mdns: RCODE, truncated known answers, TTL refresh and off-link queries") {
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(message_rules(t, &ok), seconds(60)));
  CHECK(ok);
}

TEST_CASE("mdns: three hosts starting together with one name end with distinct names") {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    net3 t(seed);
    bool ok = false;
    REQUIRE(t.n.run(three_way(t, &ok), seconds(60)));
    CHECK(ok);
  }
}

namespace {
task<void> relink(net3& t, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr");
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4));
  const bool served = a.r->current() == mdns::state::serving;
  const auto probes = a.r->stats().probes, announcements = a.r->stats().announcements;
  a.r->link_changed(false); // nothing happens on loss
  co_await t.n.ex.sleep_for(seconds(2));
  const bool quiet = a.r->stats().probes == probes;
  a.r->link_changed(true);
  co_await t.n.ex.sleep_for(seconds(5));
  *ok = served && quiet && a.r->stats().probes == probes + 3 &&
        a.r->stats().announcements == announcements + 2 && a.r->current() == mdns::state::serving &&
        std::strcmp(a.r->hostname(), "vtr") == 0;
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

namespace {
using failing_responder = mdns::responder<io::testing::failing_datagram_socket, exec::executor>;
task<void> run_failing(failing_responder& r, io::cancel_token t) { co_await r.run(t); }
} // namespace

TEST_CASE("mdns: a failing socket is waited out, not spun on") {
  // Every receive fails at once. The responder used to loop straight back to the next
  // receive; in a forked child bounded by an alarm, a spin fails the test, not hangs it.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    sim_network n(1);
    n.add_host(2);
    io::testing::failing_datagram_socket sock;
    fixed_buffer_pool<2048, 16> pool;
    mdns::config c{.seed = random::key{1, 2}};
    c.hostname = "vtr";
    failing_responder r(sock, n.ex, pool, &net::interface_address,
                        static_cast<net::stack*>(&n.hosts[0]->net), c); // the base: see below
    io::cancel_source stop;
    n.ex.spawn(run_failing(r, stop.token()));
    (void)n.run_until([&] { return n.ex.now() >= instant{seconds(30).ns}; });
    const auto errors = r.stats().receive_errors;
    stop.request_cancel();
    (void)n.run_until([] { return false; }, milliseconds(10));
    // At most one wait per second (the address check), plus one per probe or announcement.
    const bool paced = errors >= 20 && errors <= 60 && sock.receives == errors;
    ::_exit(paced ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the responder spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

TEST_CASE("mdns: with the timer heap full the responder counts it and stays suspended") {
  // No deadline can be armed: the responder's receives wait for packets instead of
  // timing out. It must suspend (the simulator then stalls), never spin.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    sim_network n(1);
    auto& st = n.add_host(2).net;
    io::cancel_source fill_src;
    std::vector<std::unique_ptr<exec::executor::deadline>> fill;
    for (;;) {
      auto d = std::make_unique<exec::executor::deadline>(n.ex, fill_src, instant::max());
      if (!d->active())
        break;
      fill.push_back(std::move(d));
    }
    responder_host rh(n, st, "vtr");
    io::cancel_source stop;
    n.ex.spawn(run_responder(*rh.r, stop.token()));
    (void)n.run_until([] { return false; }, seconds(10));
    const bool ok = rh.r->stats().timer_failures > 0;
    fill.clear();
    stop.request_cancel();
    (void)n.run_until([&] { return n.ex.stats().live_tasks == 0; }, seconds(5));
    ::_exit(ok ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the responder spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

TEST_CASE("mdns: link return probes and announces the name again") {
  net3 t;
  bool ok = false;
  REQUIRE(t.n.run(relink(t, &ok), seconds(60)));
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

namespace {
// A dotted name of `labels` labels of `len` octets each, then "x" to land on a length.
std::string dotted(int labels, std::size_t len, std::size_t last) {
  std::string s;
  for (int i = 0; i < labels; ++i)
    s += std::string(len, 'a') + ".";
  return s + std::string(last, 'x');
}
// A question message whose name is `n` in wire form (no compression).
std::size_t question_with(std::span<std::byte> msg, std::span<const std::uint8_t> n) {
  dns::writer w(msg);
  w.write_header({0, 0, 1, 0, 0, 0});
  w.bytes(std::as_bytes(n));
  w.u16(1);
  w.u16(1);
  return w.size();
}
} // namespace

TEST_CASE("mdns: DNS labels over 63 octets are refused, when read and when assigned (RFC 1035)") {
  dns::name n;
  CHECK(n.assign(dotted(0, 0, 63).c_str()));
  CHECK(!n.assign(dotted(0, 0, 64).c_str()));
  std::byte msg[128]{};
  for (std::uint8_t len : {std::uint8_t{63}, std::uint8_t{64}, std::uint8_t{0x80}}) {
    std::vector<std::uint8_t> wire(1 + 63 + 1, 'a');
    wire[0] = len; // 64 is label type 01, 0x80 type 10: both reserved
    wire.back() = 0;
    if (len != 63)
      wire.resize(1 + 64 + 1, 'a'), wire.back() = 0;
    dns::reader r(std::span(msg, question_with(msg, wire)));
    r.read_header();
    dns::reader::question q;
    CHECK_EQ(r.read_question(q), len == 63);
  }
}

TEST_CASE("mdns: DNS names over 255 octets are refused, when read and when assigned (RFC 1035)") {
  // Four 62-octet labels take 252 octets; a last label of 1 makes 255 with the root, 2 makes 256.
  dns::name n;
  REQUIRE(n.assign(dotted(4, 62, 1).c_str()));
  CHECK_EQ(n.size, 255u);
  CHECK(!n.assign(dotted(4, 62, 2).c_str()));
  std::byte msg[300]{};
  for (std::size_t last : {std::size_t{1}, std::size_t{2}}) {
    std::vector<std::uint8_t> wire;
    for (int i = 0; i < 4; ++i) {
      wire.push_back(62);
      wire.insert(wire.end(), 62, 'a');
    }
    wire.push_back(static_cast<std::uint8_t>(last));
    wire.insert(wire.end(), last, 'x');
    wire.push_back(0);
    dns::reader r(std::span(msg, question_with(msg, wire)));
    r.read_header();
    dns::reader::question q;
    CHECK_EQ(r.read_question(q), last == 1);
  }
}

TEST_CASE(
    "mdns: a DNS header round-trips its ID, every flag bit and four counts (RFC 1035 4.1.1)") {
  std::byte msg[12]{};
  dns::writer w(msg);
  const dns::header h{0xbeef, 0xffff, 1, 2, 3, 4}; // QR, OPCODE 15, AA, TC, RD, RA, Z, RCODE 15
  w.write_header(h);
  REQUIRE(w.ok());
  dns::reader r(msg);
  auto g = r.read_header();
  REQUIRE(g.has_value());
  CHECK_EQ(g->id, 0xbeef);
  CHECK_EQ(g->flags, 0xffff);
  CHECK(g->is_response());
  CHECK_EQ(g->opcode(), 15u);
  CHECK_EQ(g->qdcount, 1u);
  CHECK_EQ(g->ancount, 2u);
  CHECK_EQ(g->nscount, 3u);
  CHECK_EQ(g->arcount, 4u);
  dns::reader shortr(std::span(msg, 11));
  CHECK(!shortr.read_header().has_value());
}

TEST_CASE("mdns: a DNS question round-trips its name, type and class (RFC 1035 4.1.2)") {
  std::byte msg[64]{};
  dns::writer w(msg);
  w.write_header({0, 0, 1, 0, 0, 0});
  dns::name a;
  REQUIRE(a.assign("vtr.local"));
  w.write_question(a, 28, 0x8001);
  dns::reader r(std::span(msg, w.size()));
  r.read_header();
  dns::reader::question q;
  REQUIRE(r.read_question(q));
  CHECK(equal(q.qname, a));
  CHECK_EQ(q.type, 28u);
  CHECK_EQ(q.qclass, 0x8001u);
  dns::reader cut(std::span(msg, w.size() - 1)); // QCLASS cut short
  cut.read_header();
  CHECK(!cut.read_question(q));
}

TEST_CASE(
    "mdns: a DNS record round-trips; RDATA past the message fails the read (RFC 1035 4.1.3)") {
  std::byte msg[64]{};
  dns::writer w(msg);
  w.write_header({0, 0x8400, 0, 1, 0, 0});
  dns::name a;
  REQUIRE(a.assign("vtr.local"));
  const std::uint8_t ip[4] = {10, 0, 0, 2};
  w.write_record(a, 1, 0x8001, 120, std::as_bytes(std::span(ip)));
  dns::reader r(std::span(msg, w.size()));
  r.read_header();
  dns::reader::record rec;
  REQUIRE(r.read_record(rec));
  CHECK(equal(rec.rname, a));
  CHECK_EQ(rec.type, 1u);
  CHECK_EQ(rec.rclass, 0x8001u);
  CHECK_EQ(rec.ttl, 120u);
  REQUIRE(rec.rdata.size() == 4u);
  CHECK(std::memcmp(rec.rdata.data(), ip, 4) == 0);
  dns::reader cut(std::span(msg, w.size() - 1)); // RDLENGTH 4, three octets left
  cut.read_header();
  CHECK(!cut.read_record(rec));
  CHECK(!cut.ok());
}

// The generator seed has no default: forgetting it does not compile.
static_assert(!std::is_default_constructible_v<vtr::mdns::config>);
