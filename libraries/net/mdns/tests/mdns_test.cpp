// The mDNS responder over the native stack on a simulated segment, with querier hosts.
//
// Sections, in order (each opens with a "// --- " banner): probing, announcing and
// answering; conflicts, goodbyes and truncated queries; resource failures and link return;
// the DNS codec; RFC 6762 rows; claims around probing. `tools/check.py list "mdns: <words>"`
// finds a case by name.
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
// The responder's frames: from `set` when a test gives one, else from the default pool. One
// allocator type for every test, so the responder's type does not depend on it.
using frame_set =
    frame_pool_set<fixed_frame_pool<512, 8>, fixed_frame_pool<2048, 8>, fixed_frame_pool<16384, 2>>;
// Requests with an explicit alignment, every responder's: a coroutine frame asks for
// `natural`, the run loop's single-instance pool for its block's alignment.
std::size_t aligned_requests = 0;
struct test_frames {
  frame_set* set = nullptr;
  void* allocate(std::size_t n, std::size_t a = alloc::natural) noexcept {
    if (a != alloc::natural)
      ++aligned_requests;
    return set ? set->allocate(n, a) : alloc::default_pool::allocate(n, a);
  }
  void deallocate(void* p, std::size_t n, std::size_t a = alloc::natural) noexcept {
    if (set)
      set->deallocate(p, n, a);
    else
      alloc::default_pool::deallocate(p, n, a);
  }
};

using responder_type =
    mdns::responder<net::udp_socket, exec::executor, mdns::no_observer, test_frames>;

struct responder_host {
  responder_host(sim_network& n, net::stack& st, const char* name, frame_set* set = nullptr)
      : stack(&st), frames{set} {
    auto s = st.udp_bind(mdns::port);
    VTR_ASSERT(s.has_value());
    sock = std::move(*s);
    st.join_group(mdns::group);
    mdns::config c{.seed = random::key{0x6d64, reinterpret_cast<std::uintptr_t>(&st)}};
    c.hostname = name;
    c.on_link = &net::interface_on_link;
    r.emplace(sock, n.ex, pool, &net::interface_address, &st, c, mdns::no_observer{}, frames);
  }
  net::stack* stack;
  test_frames frames; // before the responder, which takes its frames from it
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
// Discards what `sock` has queued (here the announcements, which query() would take for
// answers).
task<void> drain(sim_network& n, net::udp_socket& sock) {
  fixed_buffer_pool<2048, 2> pool;
  for (;;) {
    io::cancel_source src;
    exec::executor::deadline dl(n.ex, src, n.ex.now() + milliseconds(1));
    auto c = co_await sock.receive_from(pool.try_acquire(), src.token());
    if (!c.status)
      co_return;
  }
}

// The basic exchanges, each run alone on a responder that has probed and announced (6 s
// after it started): each is its own test case.
enum basic_rule {
  rule_probe_announce,
  rule_legacy_unicast,
  rule_direct_unicast,
  rule_multicast,
  rule_rate_limit,
  rule_known_answer,
  rule_qu,
  rule_many_queries
};
task<void> basic(net3& t, basic_rule rule, bool* ok, frame_set* frames) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr", frames);
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  auto& qs = t.n.hosts[1]->net;
  auto mc = qs.udp_bind(mdns::port); // a querier on 5353, a multicast member
  qs.join_group(mdns::group);
  co_await t.n.ex.sleep_for(seconds(6));
  co_await drain(t.n, *mc);
  const auto& st = a.r->stats();
  const io::ipv4_endpoint g{mdns::group, mdns::port};
  auto legacy = qs.udp_bind(0);
  switch (rule) {
  case rule_probe_announce: // three probes, two announcements, then serving
    *ok = a.r->current() == mdns::state::serving && st.probes == 3 && st.announcements == 2;
    break;
  case rule_legacy_unicast: { // from an ephemeral port: a unicast reply echoing ID and
                              // question, TTL at most 10, no cache-flush
    answer l;
    co_await query(t.n, *legacy, "vtr.local", g, 0x4242, dns::class_in, &l);
    *ok = l.got && l.id == 0x4242 && l.qdcount == 1 && l.ttl <= 10 && l.address == addr(2) &&
          !l.to.is_multicast() && !(l.rclass & mdns::cache_flush);
    break;
  }
  case rule_direct_unicast: { // a query to the host's address (dig @host -p 5353), any case
    answer u;
    co_await query(t.n, *legacy, "VTR.local", {addr(2), mdns::port}, 7, dns::class_in, &u);
    *ok = u.got && u.address == addr(2);
    break;
  }
  case rule_multicast: { // a multicast response with cache-flush, TTL 120
    answer m;
    co_await query(t.n, *mc, "vtr.local", g, 0, dns::class_in, &m);
    *ok = m.got && m.to.is_multicast() && m.ttl == 120 && (m.rclass & mdns::cache_flush);
    break;
  }
  case rule_rate_limit: { // a second multicast answer within a second is not sent
    answer m, again;
    co_await query(t.n, *mc, "vtr.local", g, 0, dns::class_in, &m);
    co_await query(t.n, *mc, "vtr.local", g, 0, dns::class_in, &again, milliseconds(300));
    *ok = m.got && !again.got && st.rate_limited == 1;
    break;
  }
  case rule_known_answer: { // a known answer with the full TTL suppresses ours
    answer ka;
    co_await query(t.n, *mc, "vtr.local", g, 0, dns::class_in, &ka, milliseconds(300), true,
                   addr(2));
    *ok = !ka.got && st.suppressed == 1;
    break;
  }
  case rule_qu: { // a QU question: a unicast response to the querier's port 5353
    answer qu;
    co_await query(t.n, *mc, "vtr.local", g, 0, dns::class_in | mdns::unicast_response, &qu);
    *ok = qu.got && !qu.to.is_multicast();
    break;
  }
  case rule_many_queries: { // six legacy queries, each answered
    *ok = true;
    for (std::uint16_t id = 1; id <= 6; ++id) {
      answer l;
      co_await query(t.n, *legacy, "vtr.local", g, id, dns::class_in, &l);
      *ok = *ok && l.got && l.id == id;
    }
    break;
  }
  }
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

bool basic_rule_holds(basic_rule rule, frame_set* frames = nullptr) {
  net3 t;
  bool ok = false;
  return t.n.run(basic(t, rule, &ok, frames), seconds(60)) && ok;
}
} // namespace

// --- probing, announcing and answering ---------------------------------------------------

TEST_CASE("mdns: probes three times, announces twice, then serves (RFC 6762 8.1, 8.3)") {
  CHECK(basic_rule_holds(rule_probe_announce));
}
TEST_CASE(
    "mdns: a legacy unicast query gets a unicast reply echoing ID and question (RFC 6762 6.7)") {
  CHECK(basic_rule_holds(rule_legacy_unicast));
}
TEST_CASE("mdns: a query sent to the host's address is answered, names in any case") {
  CHECK(basic_rule_holds(rule_direct_unicast));
}
TEST_CASE("mdns: a multicast query gets a multicast answer with cache-flush and TTL 120") {
  CHECK(basic_rule_holds(rule_multicast));
}
TEST_CASE("mdns: a record is multicast at most once a second (RFC 6762 6)") {
  CHECK(basic_rule_holds(rule_rate_limit));
}
TEST_CASE("mdns: a known answer with the full TTL suppresses ours (RFC 6762 7.1)") {
  CHECK(basic_rule_holds(rule_known_answer));
}
TEST_CASE("mdns: a QU question gets a unicast answer to the querier (RFC 6762 5.4)") {
  CHECK(basic_rule_holds(rule_qu));
}

TEST_CASE("mdns: the responder's coroutine frames all come from its Frames allocator") {
  // All of them, none left behind.
  frame_set frames; // the large class for Clang -O2, which merges callee frames (HALO)
  CHECK(basic_rule_holds(rule_qu, &frames));
  // The README's figure: at most 5 frames live at once (the sum of each class's peak; 5
  // with GCC 14, 2 with Clang 20 -O2).
  CHECK(frames.pool<0>().high_water() + frames.pool<1>().high_water() +
            frames.pool<2>().high_water() <=
        5u);
  CHECK(frames.allocations() > 0);
  CHECK_EQ(frames.fallbacks(), 0u);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("mdns: the messages the responder handles share one frame block") {
  // CA-8: each received message is handled in a frame from the run loop's single-instance
  // pool, its block replaced only by a larger frame. Six queries (and the responder's own
  // probes and announcements, looped back); without the reuse each would take a block.
  aligned_requests = 0;
  CHECK(basic_rule_holds(rule_many_queries));
  CHECK(aligned_requests <= 2); // none where Clang -O2 folds the frame into the loop's (HALO)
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

// --- conflicts, goodbyes and truncated queries (RFC 6762) --------------------------------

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

// RFC 6762 6.1 (NSEC for types we lack, and as additional data) and 10.1 (goodbye on
// stop). Each runs alone on a serving responder: each is its own test case.
enum nsec_rule { rule_nsec_missing, rule_nsec_additional, rule_goodbye };
task<void> nsec_and_goodbye(net3& t, nsec_rule rule, bool* ok) {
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
  seen.clear(); // the announcements
  switch (rule) {
  case rule_nsec_missing: // AAAA: we have none, so an NSEC saying only A exists
    co_await send_dns(*mc, "vtr.local", dns::type_aaaa, false);
    co_await t.n.ex.sleep_for(milliseconds(100));
    *ok = count(seen, "vtr.local", dns::type_nsec, false) == 1 && a.r->stats().nsec_answers == 1 &&
          count(seen, "vtr.local", dns::type_a, false) == 0;
    break;
  case rule_nsec_additional: { // an A query: the A record, with NSEC as additional data
    co_await send_dns(*mc, "vtr.local", dns::type_a, false);
    co_await t.n.ex.sleep_for(milliseconds(100));
    bool answer = false, additional = false;
    for (auto& s : seen) {
      answer |= s.type == dns::type_a && !s.additional;
      additional |= s.type == dns::type_nsec && s.additional;
    }
    *ok = answer && additional;
    break;
  }
  case rule_goodbye: // stop: a goodbye (TTL 0) for the announced record
    rstop.request_cancel();
    co_await t.n.ex.sleep_for(milliseconds(100));
    *ok = count(seen, "vtr.local", dns::type_a, true) == 1 && a.r->stats().goodbyes == 1;
    break;
  }
  *ok = *ok && served;
  rstop.request_cancel(); // the responder ends before `rstop` does
  co_await t.n.ex.sleep_for(milliseconds(100));
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

bool nsec_rule_holds(nsec_rule rule) {
  net3 t;
  bool ok = false;
  return t.n.run(nsec_and_goodbye(t, rule, &ok), seconds(60)) && ok;
}

// Conflicts after probing (RFC 6762 9): each rule runs alone on a serving responder at
// 10.0.0.2 and is its own test case.
enum conflict_rule { rule_stray_port, rule_reprobe, rule_foreign_goodbye, rule_late_prober };
task<void> after_probing(net3& t, conflict_rule rule, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr"); // 10.0.0.2
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4));
  const bool served = a.r->current() == mdns::state::serving;
  auto rogue = t.n.hosts[1]->net.udp_bind(mdns::port);
  switch (rule) {
  case rule_stray_port: { // a response from a port other than 5353 is ignored (RFC 6762 6)
    auto stray = t.n.hosts[1]->net.udp_bind(0);
    co_await send_dns(*stray, "vtr.local", 0, true, addr(3));
    co_await t.n.ex.sleep_for(milliseconds(50));
    *ok = a.r->current() == mdns::state::serving && a.r->stats().ignored == 1;
    break;
  }
  case rule_reprobe: { // a conflicting response sends the name back to probing; nobody
                       // defends it, so the name is kept
    co_await send_dns(*rogue, "vtr.local", 0, true, addr(3));
    co_await t.n.ex.sleep_for(milliseconds(50));
    const bool reprobing = a.r->current() == mdns::state::probing;
    co_await t.n.ex.sleep_for(seconds(4));
    *ok = reprobing && a.r->current() == mdns::state::serving &&
          std::strcmp(a.r->hostname(), "vtr") == 0 && a.r->stats().reprobes == 1;
    break;
  }
  case rule_foreign_goodbye: // a goodbye from someone else is no conflict
    co_await send_dns(*rogue, "vtr.local", 0, true, addr(3), 0);
    co_await t.n.ex.sleep_for(milliseconds(50));
    *ok = a.r->current() == mdns::state::serving && a.r->stats().reprobes == 0;
    break;
  case rule_late_prober: { // a host that later probes the name is defended against, renames
    responder_host late(t.n, t.n.hosts[2]->net, "vtr"); // 10.0.0.4 would win a tie-break
    t.n.ex.spawn(run_responder(*late.r, t.stop.token()));
    co_await t.n.ex.sleep_for(seconds(6));
    *ok = std::strcmp(a.r->hostname(), "vtr") == 0 && a.r->current() == mdns::state::serving &&
          std::strcmp(late.r->hostname(), "vtr-2") == 0 &&
          late.r->current() == mdns::state::serving;
    t.stop.request_cancel();
    co_await t.n.ex.sleep_for(milliseconds(1));
    *ok = *ok && served;
    co_return;
  }
  }
  *ok = *ok && served;
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

bool conflict_rule_holds(conflict_rule rule) {
  net3 t;
  bool ok = false;
  return t.n.run(after_probing(t, rule, &ok), seconds(60)) && ok;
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
// (unicast only from the local subnet). Each rule runs alone on a responder that is
// serving, and is judged by the counters' change during it: each is its own test case.
enum message_rule {
  rule_rcode,
  rule_truncated_waits,
  rule_truncated_known,
  rule_ttl_refresh,
  rule_off_subnet,
  rule_truncated_merge,
  rule_truncated_qu
};
task<void> message_rules(net3& t, message_rule rule, bool* ok) {
  responder_host a(t.n, t.n.hosts[0]->net, "vtr"); // 10.0.0.2
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4));
  const auto& st = a.r->stats();
  const auto base = st; // counts at the start of the rule
  auto q = t.n.hosts[1]->net.udp_bind(mdns::port);
  const io::ipv4_endpoint g{mdns::group, mdns::port};
  switch (rule) {
  case rule_rcode: // a query with a nonzero RCODE is ignored
    co_await send_raw(*q, g, 0x0003, 1, "vtr.local");
    co_await t.n.ex.sleep_for(milliseconds(50));
    *ok = st.ignored == base.ignored + 1 && st.answered_multicast == base.answered_multicast;
    break;
  case rule_truncated_waits: { // a truncated query is answered after 400-500 ms, not at once
    co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
    co_await t.n.ex.sleep_for(milliseconds(300));
    const bool waited =
        st.deferred == base.deferred + 1 && st.answered_multicast == base.answered_multicast;
    co_await t.n.ex.sleep_for(milliseconds(300));
    *ok = waited && st.answered_multicast == base.answered_multicast + 1;
    break;
  }
  case rule_truncated_known: // ... unless the continuation lists our answer as known
    co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
    co_await t.n.ex.sleep_for(milliseconds(100));
    co_await send_raw(*q, g, 0, 0, "vtr.local", addr(2));
    co_await t.n.ex.sleep_for(milliseconds(700));
    *ok = st.answered_multicast == base.answered_multicast && st.suppressed == base.suppressed + 1;
    break;
  case rule_ttl_refresh: // our record from another responder with under half its TTL
    co_await send_raw(*q, g, dns::flag_qr | dns::flag_aa, 0, "vtr.local", addr(2), 30);
    co_await t.n.ex.sleep_for(milliseconds(50));
    *ok = st.refreshed == base.refreshed + 1 &&
          st.answered_multicast == base.answered_multicast + 1; // is announced again
    break;
  case rule_off_subnet: { // a unicast query from off the subnet is ignored
    t.n.hosts[2]->net.configure({io::ipv4_address::from_octets(192, 168, 5, 5), 24, addr(2)});
    auto off = t.n.hosts[2]->net.udp_bind(0);
    co_await send_raw(*off, {addr(2), mdns::port}, 0, 1, "vtr.local");
    co_await t.n.ex.sleep_for(milliseconds(200));
    *ok = st.ignored == base.ignored + 1 && st.legacy_unicast == base.legacy_unicast;
    break;
  }
  case rule_truncated_merge: // two truncated queries in one wait: one planned answer
    co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
    co_await t.n.ex.sleep_for(milliseconds(100));
    co_await send_raw(*q, g, 0x0200, 1, "vtr.local");
    co_await t.n.ex.sleep_for(milliseconds(700));
    *ok = st.deferred == base.deferred + 2 && st.answered_multicast == base.answered_multicast + 1;
    break;
  case rule_truncated_qu: { // a truncated QU question: unicast, after the same wait
    co_await send_raw(*q, g, 0x0200, 1, "vtr.local", {}, 120, dns::class_in | 0x8000);
    co_await t.n.ex.sleep_for(milliseconds(300));
    const bool held = st.answered_unicast == base.answered_unicast;
    co_await t.n.ex.sleep_for(milliseconds(300));
    *ok = held && st.answered_unicast == base.answered_unicast + 1;
    break;
  }
  }
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

bool message_rule_holds(message_rule rule) {
  net3 t;
  bool ok = false;
  return t.n.run(message_rules(t, rule, &ok), seconds(60)) && ok;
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

TEST_CASE("mdns: a question for a type we lack gets an NSEC (RFC 6762 6.1)") {
  CHECK(nsec_rule_holds(rule_nsec_missing));
}
TEST_CASE("mdns: an answer carries the NSEC as additional data (RFC 6762 6.1)") {
  CHECK(nsec_rule_holds(rule_nsec_additional));
}
TEST_CASE("mdns: stopping sends a goodbye for the announced record (RFC 6762 10.1)") {
  CHECK(nsec_rule_holds(rule_goodbye));
}

TEST_CASE("mdns: a response from a port other than 5353 is ignored (RFC 6762 6)") {
  CHECK(conflict_rule_holds(rule_stray_port));
}
TEST_CASE("mdns: a conflict after probing re-probes, and an undefended name is kept (RFC 6762 9)") {
  CHECK(conflict_rule_holds(rule_reprobe));
}
TEST_CASE("mdns: another host's goodbye for our name is no conflict (RFC 6762 9)") {
  CHECK(conflict_rule_holds(rule_foreign_goodbye));
}
TEST_CASE("mdns: a late prober for our name is defended against and renames (RFC 6762 8.1, 9)") {
  CHECK(conflict_rule_holds(rule_late_prober));
}

TEST_CASE("mdns: a query with a nonzero RCODE is ignored (RFC 6762 18.11)") {
  CHECK(message_rule_holds(rule_rcode));
}
TEST_CASE("mdns: a truncated query is answered after 400-500 ms (RFC 6762 7.2)") {
  CHECK(message_rule_holds(rule_truncated_waits));
}
TEST_CASE("mdns: a known answer in a truncated query's continuation suppresses (RFC 6762 7.2)") {
  CHECK(message_rule_holds(rule_truncated_known));
}
TEST_CASE("mdns: our record seen with under half its TTL is announced again (RFC 6762 6.6)") {
  CHECK(message_rule_holds(rule_ttl_refresh));
}
TEST_CASE("mdns: a unicast query from off the subnet is ignored (RFC 6762 11)") {
  CHECK(message_rule_holds(rule_off_subnet));
}
TEST_CASE("mdns: two truncated queries in one wait get one answer (RFC 6762 7.2)") {
  CHECK(message_rule_holds(rule_truncated_merge));
}
TEST_CASE("mdns: a truncated QU question is answered by unicast after the wait (RFC 6762 7.2)") {
  CHECK(message_rule_holds(rule_truncated_qu));
}

TEST_CASE("mdns: three hosts starting together with one name end with distinct names") {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    net3 t(seed);
    bool ok = false;
    REQUIRE(t.n.run(three_way(t, &ok), seconds(60)));
    CHECK(ok);
  }
}

// --- resource failures and link return ---------------------------------------------------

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
    // Sends fail too, so the first probe is sent again every probe interval (250 ms) and the
    // name is never claimed: at most one wait per second (the address check) plus four
    // probe attempts.
    const bool paced = errors >= 20 && errors <= 160 && sock.receives == errors &&
                       r.current() == mdns::state::probing && r.stats().probes == 0 &&
                       r.stats().send_failures > 0;
    vtr::testing::exit_child(paced ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the responder spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

TEST_CASE("mdns: with its buffer pool empty the responder waits, then serves once it refills") {
  // Every lease taken before the responder starts: it can neither receive nor send. It
  // must wait (at most a wakeup a second), not spin; in a forked child bounded by an alarm.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    sim_network n(1);
    auto& st = n.add_host(2).net;
    responder_host rh(n, st, "vtr");
    std::vector<vtr::lease> held;
    for (auto l = rh.pool.try_acquire(); !l.empty(); l = rh.pool.try_acquire())
      held.push_back(std::move(l));
    io::cancel_source stop;
    n.ex.spawn(run_responder(*rh.r, stop.token()));
    const auto resumed = n.ex.stats().resumed;
    (void)n.run_until([&] { return n.ex.now() >= instant{seconds(10).ns}; });
    const auto wakeups = n.ex.stats().resumed - resumed;
    const bool waited = wakeups <= 40 && rh.r->current() != mdns::state::serving;
    held.clear();
    const bool served =
        n.run_until([&] { return rh.r->current() == mdns::state::serving; }, seconds(10));
    stop.request_cancel();
    (void)n.run_until([&] { return n.ex.stats().live_tasks == 0; }, seconds(5));
    vtr::testing::exit_child(waited && served ? 0 : 1);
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
    vtr::testing::exit_child(ok ? 0 : 1);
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

// --- the DNS codec (RFC 1035) ------------------------------------------------------------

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

// --- RFC 6762 rows: header bits, timing and what is answered -----------------------------

namespace {
// The DNS payload of every UDP datagram from `from`:5353 seen on the segment.
struct wire_msg {
  instant at;
  io::ipv4_address to;
  std::uint16_t to_port = 0;
  std::vector<std::byte> dns;
};
task<void> capture_dns(sim_network& n, sim::packet_port& p, io::ipv4_address from,
                       std::vector<wire_msg>* out, io::cancel_token t) {
  fixed_buffer_pool<2048, 4> pool;
  for (;;) {
    auto c = co_await p.receive(pool.try_acquire(), t);
    if (!c.status)
      co_return;
    auto f = c.buffer.bytes();
    if (f.size() < 42 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<int>(f[23]) != ip::proto::udp || load_be32(f.data() + 26) != from.value)
      continue;
    const std::size_t u = 14 + 4 * (std::to_integer<std::size_t>(f[14]) & 0xf);
    const std::size_t len = load_be16(f.data() + u + 4);
    if (load_be16(f.data() + u) != mdns::port || len < 8 || u + len > f.size())
      continue;
    auto payload = f.subspan(u + 8, len - 8);
    out->push_back({n.ex.now(),
                    {load_be32(f.data() + 30)},
                    load_be16(f.data() + u + 2),
                    {payload.begin(), payload.end()}});
  }
}

struct dns_msg {
  dns::header h;
  std::vector<dns::reader::question> qs;
  std::vector<dns::reader::record> an, ns, ar;
};
void read_records(dns::reader& r, unsigned k, std::vector<dns::reader::record>& v) {
  for (unsigned i = 0; i < k; ++i) {
    dns::reader::record rr;
    if (r.read_record(rr))
      v.push_back(rr);
  }
}
dns_msg parse(const wire_msg& m) {
  dns_msg d;
  dns::reader r(m.dns);
  auto h = r.read_header();
  if (!h)
    return d;
  d.h = *h;
  for (unsigned i = 0; i < h->qdcount; ++i) {
    dns::reader::question q;
    if (r.read_question(q))
      d.qs.push_back(q);
  }
  read_records(r, h->ancount, d.an);
  read_records(r, h->nscount, d.ns);
  read_records(r, h->arcount, d.ar);
  return d;
}

struct q_spec {
  const char* name;
  std::uint16_t type;
  std::uint16_t qclass = dns::class_in;
};
struct rr_spec {
  const char* name;
  io::ipv4_address a;
  std::uint32_t ttl = 120;
};
// Sends a message of questions, answers and authority records (A records) to `to`.
task<void> send_msg(net::udp_socket& sock, io::ipv4_endpoint to, std::uint16_t id,
                    std::uint16_t flags, std::vector<q_spec> qs, std::vector<rr_spec> an = {},
                    std::vector<rr_spec> ns = {}) {
  fixed_buffer_pool<2048, 2> pool;
  auto l = pool.try_acquire();
  dns::writer w(l.spare());
  w.write_header({id, flags, static_cast<std::uint16_t>(qs.size()),
                  static_cast<std::uint16_t>(an.size()), static_cast<std::uint16_t>(ns.size()), 0});
  for (const auto& q : qs) {
    dns::name n;
    n.assign(q.name);
    w.write_question(n, q.type, q.qclass);
  }
  for (const auto* sec : {&an, &ns})
    for (const auto& rr : *sec) {
      dns::name n;
      n.assign(rr.name);
      std::byte rd[4];
      store_be32(rd, rr.a.value);
      w.write_record(n, dns::type_a, dns::class_in, rr.ttl, rd);
    }
  l.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await sock.send_to(std::move(l), to);
}

// Step i of wire_rules runs from mark[i] to mark[i + 1].
constexpr int wire_steps = 10;
task<void> wire_rules(net3& t, sim::packet_port& sn, std::vector<wire_msg>* out, instant* mark) {
  io::cancel_source sniff_stop;
  t.n.ex.spawn(capture_dns(t.n, sn, addr(2), out, sniff_stop.token()));
  responder_host a(t.n, t.n.hosts[0]->net, "vtr");
  t.n.ex.spawn(run_responder(*a.r, t.stop.token()));
  co_await t.n.ex.sleep_for(seconds(4)); // probed and announced
  auto& qs = t.n.hosts[1]->net;
  auto mc = qs.udp_bind(mdns::port);
  auto legacy = qs.udp_bind(0);
  const io::ipv4_endpoint g{mdns::group, mdns::port};
  const auto gap = milliseconds(1500); // past the one-second multicast rate limit
  // 0: a query with a nonzero ID and RD, Z, AD and CD set: those are ignored.
  mark[0] = t.n.ex.now();
  co_await send_msg(*mc, g, 0x1234, 0x0100 | 0x0040 | 0x0020 | 0x0010,
                    {{"vtr.local", dns::type_a}});
  co_await t.n.ex.sleep_for(gap);
  // 1: two questions, A and AAAA: both answered, after 20-120 ms, in one message.
  mark[1] = t.n.ex.now();
  co_await send_msg(*mc, g, 0, 0, {{"vtr.local", dns::type_a}, {"vtr.local", dns::type_aaaa}});
  co_await t.n.ex.sleep_for(gap);
  // 2: qtype ANY, qclass ANY.
  mark[2] = t.n.ex.now();
  co_await send_msg(*mc, g, 0, 0, {{"vtr.local", dns::type_any, dns::type_any}});
  co_await t.n.ex.sleep_for(gap);
  // 3: a known answer with under half the TTL does not suppress.
  mark[3] = t.n.ex.now();
  co_await send_msg(*mc, g, 0, 0, {{"vtr.local", dns::type_a}}, {{"vtr.local", addr(2), 59}});
  co_await t.n.ex.sleep_for(gap);
  // 4: a query, then 300 ms later (past the probe answers' 250 ms floor, inside the 1 s
  // limit) a probe for our name: the probe is answered at once.
  mark[4] = t.n.ex.now();
  co_await send_msg(*mc, g, 0, 0, {{"vtr.local", dns::type_a}});
  co_await t.n.ex.sleep_for(milliseconds(300));
  co_await send_msg(*mc, g, 0, 0, {{"vtr.local", dns::type_any}}, {}, {{"vtr.local", addr(3)}});
  co_await t.n.ex.sleep_for(gap);
  // 5: another responder's record is not cached and answered by us.
  mark[5] = t.n.ex.now();
  co_await send_msg(*mc, g, 0, dns::flag_qr | dns::flag_aa, {}, {{"other.local", addr(3)}});
  co_await t.n.ex.sleep_for(milliseconds(100));
  co_await send_msg(*mc, g, 0, 0, {{"other.local", dns::type_a}});
  co_await t.n.ex.sleep_for(gap);
  // 6: a question inside a response is ignored.
  mark[6] = t.n.ex.now();
  co_await send_msg(*mc, g, 0, dns::flag_qr | dns::flag_aa, {{"vtr.local", dns::type_a}});
  co_await t.n.ex.sleep_for(gap);
  // 7: legacy unicast (from an ephemeral port).
  mark[7] = t.n.ex.now();
  co_await send_msg(*legacy, g, 0x4242, 0, {{"vtr.local", dns::type_a}});
  co_await t.n.ex.sleep_for(gap);
  // 8: a QU question.
  mark[8] = t.n.ex.now();
  co_await send_msg(*mc, g, 0, 0,
                    {{"vtr.local", dns::type_a, dns::class_in | mdns::unicast_response}});
  co_await t.n.ex.sleep_for(gap);
  // 9: a minute of quiet: no periodic announcements.
  mark[9] = t.n.ex.now();
  co_await t.n.ex.sleep_for(seconds(60));
  mark[10] = t.n.ex.now();
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
  sniff_stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}

bool has_a(const std::vector<dns::reader::record>& v) {
  for (const auto& r : v)
    if (r.type == dns::type_a)
      return true;
  return false;
}
// An NSEC record in the restricted form (6.1): for our name, with the record's TTL, and
// its next domain name our own name, uncompressed.
bool has_nsec(const dns_msg& d) {
  static constexpr unsigned char own[] = "\3vtr\5local";
  for (const auto* v : {&d.an, &d.ar})
    for (const auto& r : *v)
      if (r.type == dns::type_nsec && r.ttl == 120 && r.rdata.size() > sizeof own &&
          std::memcmp(r.rdata.data(), own, sizeof own) == 0)
        return true;
  return false;
}
// One capture of wire_rules, shared by the test cases below (each checks one rule on it;
// the steps are spaced past the rate limit, so they do not interact).
struct wire_run {
  bool ran = false;
  std::vector<wire_msg> wire;
  instant mark[wire_steps + 1]{};
  std::vector<const wire_msg*> step[wire_steps], before;
};
const wire_run& wire_capture() {
  static wire_run r = [] {
    wire_run w;
    net3 t;
    sim::packet_port sn(t.n.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0x99}});
    w.ran = t.n.run(wire_rules(t, sn, &w.wire, w.mark), seconds(120)) &&
            w.mark[wire_steps] != instant{};
    return w;
  }();
  if (r.before.empty())
    for (const auto& m : r.wire) {
      if (m.at < r.mark[0]) {
        r.before.push_back(&m);
        continue;
      }
      for (int i = 0; i < wire_steps; ++i)
        if (m.at >= r.mark[i] && m.at < r.mark[i + 1])
          r.step[i].push_back(&m);
    }
  return r;
}
bool legacy_reply(const wire_msg& m) { return m.to_port != mdns::port; }
} // namespace

TEST_CASE("mdns: sent messages set only QR and AA, AA exactly in responses (RFC 6762 18)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  for (const auto& m : w.wire) {
    const dns_msg d = parse(m);
    // 18.2-18.11: only QR and AA may be set; opcode and rcode are zero.
    CHECK_EQ(d.h.flags & ~(dns::flag_qr | dns::flag_aa), 0);
    // 18.3, 18.4: AA set in responses, clear in queries (probes).
    CHECK_EQ((d.h.flags & dns::flag_aa) != 0, d.h.is_response());
  }
}
TEST_CASE("mdns: sent messages have ID zero; a legacy reply echoes the query's (RFC 6762 18.1)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  for (const auto& m : w.wire)
    CHECK_EQ(parse(m).h.id, legacy_reply(m) ? 0x4242 : 0); // the query in step 0 had 0x1234
}
TEST_CASE("mdns: responses carry no questions, except legacy replies (RFC 6762 6, 6.7)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  for (const auto& m : w.wire)
    if (const dns_msg d = parse(m); d.h.is_response())
      CHECK_EQ(d.qs.size(), legacy_reply(m) ? 1u : 0u);
}
TEST_CASE("mdns: cache-flush on unique answers, not in legacy replies or probes (RFC 6762 10.2)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  for (const auto& m : w.wire) {
    const dns_msg d = parse(m);
    for (const auto& r : d.an)
      if (r.type == dns::type_a && r.ttl > 0)
        CHECK_EQ((r.rclass & mdns::cache_flush) != 0, !legacy_reply(m));
    for (const auto& r : d.ns)
      CHECK_EQ(r.rclass & mdns::cache_flush, 0);
  }
}
TEST_CASE("mdns: two announcements a second apart, none in a quiet minute (RFC 6762 8.3)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  std::vector<instant> ann;
  unsigned probes = 0;
  for (auto* m : w.before)
    (parse(*m).h.is_response() ? (ann.push_back(m->at), probes) : ++probes);
  CHECK_EQ(probes, 3u);
  REQUIRE(ann.size() == 2u);
  CHECK(ann[1] - ann[0] >= seconds(1));
  CHECK(w.step[9].empty());
}
TEST_CASE(
    "mdns: a unique record is answered at once; RD, Z, AD and CD are ignored (RFC 6762 6, 18)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  REQUIRE(w.step[0].size() == 1u);
  CHECK(w.step[0][0]->at - w.mark[0] < milliseconds(10));
  CHECK(w.step[0][0]->to == mdns::group);
}
TEST_CASE("mdns: a two-question query gets one answer with both, 20-120 ms later (RFC 6762 6.3)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  REQUIRE(w.step[1].size() == 1u); // A, and the NSEC (restricted form) for AAAA
  CHECK(w.step[1][0]->at - w.mark[1] >= milliseconds(20));
  CHECK(w.step[1][0]->at - w.mark[1] <= milliseconds(121));
  CHECK(has_a(parse(*w.step[1][0]).an));
  CHECK(has_nsec(parse(*w.step[1][0])));
}
TEST_CASE("mdns: qtype ANY with qclass ANY returns the A record (RFC 6762 6.5)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  REQUIRE(w.step[2].size() == 1u);
  CHECK(has_a(parse(*w.step[2][0]).an));
}
TEST_CASE("mdns: a known answer with under half the TTL does not suppress (RFC 6762 7.1)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  CHECK_EQ(w.step[3].size(), 1u);
}
TEST_CASE("mdns: a probe is answered at once, inside the multicast rate limit (RFC 6762 6)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  REQUIRE(w.step[4].size() == 2u);
  CHECK(w.step[4][1]->at - w.step[4][0]->at < milliseconds(310));
}
TEST_CASE("mdns: a record learned from another responder is not answered (RFC 6762 6)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  CHECK(w.step[5].empty());
}
TEST_CASE("mdns: a question inside a received response is ignored (RFC 6762 6)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  CHECK(w.step[6].empty());
}
TEST_CASE("mdns: a legacy unicast reply goes to the query's source (RFC 6762 6.7)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  REQUIRE(w.step[7].size() == 1u);
  CHECK(w.step[7][0]->to == addr(3));
  CHECK(legacy_reply(*w.step[7][0]));
}
TEST_CASE("mdns: a QU answer goes by unicast to the querier's port 5353 (RFC 6762 5.4)") {
  const auto& w = wire_capture();
  REQUIRE(w.ran);
  REQUIRE(w.step[8].size() == 1u);
  CHECK(w.step[8][0]->to == addr(3));
  CHECK_EQ(w.step[8][0]->to_port, mdns::port);
}

// --- claims around probing (RFC 6762 6, 8.1) ---------------------------------------------

namespace {
// RFC 6762 8.1 (a conflict before the first probe is stale) and 6 (unicast responses only
// within two seconds of our QU probe). A fixed seed puts the first probe after 1 ms.
task<void> stale_and_unicast(net3& t, bool* steps) {
  net::stack& st = t.n.hosts[0]->net; // the base, as the void* context expects
  auto s = st.udp_bind(mdns::port);
  st.join_group(mdns::group);
  fixed_buffer_pool<2048, 16> pool;
  mdns::config c{.seed = random::key{0x5354, 0x414c}};
  c.hostname = "vtr";
  c.on_link = &net::interface_on_link;
  test_frames frames;
  responder_type r(*s, t.n.ex, pool, &net::interface_address, &st, c, {}, frames);
  t.n.ex.spawn(run_responder(r, t.stop.token()));
  auto rogue = t.n.hosts[1]->net.udp_bind(mdns::port);
  const io::ipv4_endpoint g{mdns::group, mdns::port};
  const io::ipv4_endpoint direct{addr(2), mdns::port};
  const std::vector<rr_spec> claim{{"vtr.local", addr(3)}};
  co_await send_msg(*rogue, g, 0, dns::flag_qr | dns::flag_aa, {}, claim);
  co_await t.n.ex.sleep_for(milliseconds(1));
  steps[0] = r.stats().probes == 0; // the claim arrived before the first probe
  co_await t.n.ex.sleep_for(seconds(4));
  steps[1] = r.current() == mdns::state::serving && std::strcmp(r.hostname(), "vtr") == 0 &&
             r.stats().conflicts == 0;
  // Serving, our QU probe long past: a unicast claim is ignored.
  const auto ignored = r.stats().ignored;
  co_await send_msg(*rogue, direct, 0, dns::flag_qr | dns::flag_aa, {}, claim);
  co_await t.n.ex.sleep_for(milliseconds(10));
  steps[2] = r.stats().ignored == ignored + 1 && r.current() == mdns::state::serving;
  // A multicast claim sends us back to probing; within 2 s of the new QU probe a unicast
  // claim is taken, and while probing it costs us the name.
  co_await send_msg(*rogue, g, 0, dns::flag_qr | dns::flag_aa, {}, claim);
  const auto probes = r.stats().probes;
  for (int i = 0; i < 200 && r.stats().probes == probes; ++i)
    co_await t.n.ex.sleep_for(milliseconds(5));
  co_await send_msg(*rogue, direct, 0, dns::flag_qr | dns::flag_aa, {}, claim);
  co_await t.n.ex.sleep_for(seconds(5));
  steps[3] = std::strcmp(r.hostname(), "vtr-2") == 0 && r.current() == mdns::state::serving;
  t.stop.request_cancel();
  co_await t.n.ex.sleep_for(milliseconds(1));
}
} // namespace

namespace {
struct stale_steps {
  bool ran = false;
  bool steps[4]{};
};
stale_steps run_stale_and_unicast() {
  net3 t;
  stale_steps s;
  s.ran = t.n.run(stale_and_unicast(t, s.steps), seconds(30));
  return s;
}
} // namespace

TEST_CASE("mdns: a claim from before the first probe is stale and costs nothing (RFC 6762 8.1)") {
  const auto s = run_stale_and_unicast();
  REQUIRE(s.ran);
  CHECK(s.steps[0]); // the claim arrived before the first probe
  CHECK(s.steps[1]); // and the name was kept, with no conflict counted
}

TEST_CASE("mdns: a unicast claim counts only within 2 s of our QU probe (RFC 6762 6)") {
  const auto s = run_stale_and_unicast();
  REQUIRE(s.ran);
  CHECK(s.steps[2]); // serving, the QU probe long past: ignored
  CHECK(s.steps[3]); // just after a new QU probe: taken, and the name is lost
}
