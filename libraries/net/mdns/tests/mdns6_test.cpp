// The mDNS responder over a dual-stack IPv6 socket (decision 0044): AAAA records next to the
// A record, both multicast groups, the other family's records as additional data, per
// record known-answer suppression, conflicts and the tie-break over the whole record set,
// goodbyes for a lost family, and IPv6 unicast sources. The native stack with IPv6 on a
// simulated segment; a querier host captures everything sent to 5353 and sends crafted
// messages.
#include <vtr/net/testing/sim_network.hpp>

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
using network = net::testing::basic_sim_network<net::testing::with_ipv6>;
using host_type = network::host_type;
using responder6 = mdns::responder<net::legacy::udp6_socket, exec::executor>;

io::ipv6_address v6(std::uint16_t g0, std::uint16_t last) {
  return io::ipv6_address::from_groups(g0, 0xdb8, 0, 1, 0, 0, 0, last);
}
dns::name named(const char* s) {
  dns::name n;
  n.assign(s);
  return n;
}

// One record of a captured message, and the message.
struct rec {
  dns::name name;
  std::uint16_t type = 0, rclass = 0;
  std::uint32_t ttl = 0;
  std::vector<std::byte> rdata;
  int section = 0; // 1 answer, 2 authority, 3 additional
};
struct message {
  io::ipv6_endpoint from{};
  io::ipv6_address to{};
  dns::header h{};
  std::vector<dns::reader::question> questions;
  std::vector<rec> records;
  [[nodiscard]] std::size_t count(std::uint16_t type, int section) const {
    return static_cast<std::size_t>(
        std::count_if(records.begin(), records.end(),
                      [&](const rec& r) { return r.type == type && r.section == section; }));
  }
  [[nodiscard]] bool v4() const { return from.address().is_v4_mapped(); }
};

std::vector<std::byte> bytes_of(const io::ipv6_address& a) {
  std::vector<std::byte> b(16);
  std::memcpy(b.data(), a.bytes.data(), 16);
  return b;
}
std::vector<std::byte> bytes_of(io::ipv4_address a) {
  std::vector<std::byte> b(4);
  store_be32(b.data(), a.value);
  return b;
}

// A record to put in a crafted message.
struct out_rec {
  std::uint16_t type;
  std::uint32_t ttl;
  std::vector<std::byte> rdata;
};
// A query (or, with `response`, a response) about `qname`.
struct crafted {
  std::uint16_t id = 0;
  bool response = false;
  std::optional<std::uint16_t> qtype = {}; // the question's type, if any
  std::uint16_t qclass = dns::class_in;
  std::vector<out_rec> answers = {}, authority = {};
};

struct listener {
  net::legacy::udp6_socket sock;
  fixed_buffer_pool<2048, 8> pool;
  std::vector<message> got;
};

task<void> listen(listener& l, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await l.sock.receive_from(l.pool.try_acquire(), stop);
    if (!c.status)
      continue;
    message m;
    m.from = c.status->source;
    m.to = c.status->destination;
    dns::reader r(c.buffer.bytes());
    auto h = r.read_header();
    if (!h)
      continue;
    m.h = *h;
    for (unsigned i = 0; i < h->qdcount; ++i) {
      dns::reader::question q;
      if (!r.read_question(q))
        break;
      m.questions.push_back(q);
    }
    const unsigned counts[3] = {h->ancount, h->nscount, h->arcount};
    for (int s = 0; s < 3; ++s) {
      for (unsigned i = 0; i < counts[s]; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        m.records.push_back(
            {rr.rname, rr.type, rr.rclass, rr.ttl, {rr.rdata.begin(), rr.rdata.end()}, s + 1});
      }
    }
    l.got.push_back(std::move(m));
  }
}

// The lab: host 1 runs the responder ("box"), host 2 is the querier. The responder's
// addresses come from the stack unless a test sets `fake6` (then those are its IPv6
// addresses) or clears `v4`.
struct lab {
  lab(bool start, std::initializer_list<io::ipv6_address> fake)
      : lab(start, std::optional(std::vector<io::ipv6_address>(fake))) {}
  explicit lab(bool start = true, std::optional<std::vector<io::ipv6_address>> fake = std::nullopt)
      : fake6(std::move(fake)) {
    rh = &n.add_host(1);
    qh = &n.add_host(2);
    for (host_type* h : {rh, qh}) {
      REQUIRE(h->net.join_group(mdns::group));
      REQUIRE(h->net.join_group6(mdns::group6));
    }
    auto rs = net::legacy::udp6_bind(rh->net, mdns::port);
    auto qs = net::legacy::udp6_bind(qh->net, mdns::port);
    REQUIRE(rs.has_value());
    REQUIRE(qs.has_value());
    rsock = std::move(*rs);
    q.sock = std::move(*qs);
    REQUIRE(n.run_until(
        [&] { return !rh->net.ipv6_link_local().is_any() && !qh->net.ipv6_link_local().is_any(); },
        seconds(10)));
    n.ex.spawn(listen(q, stop.token()));
    if (start)
      begin();
  }
  ~lab() {
    run_stop.request_cancel();
    stop.request_cancel();
    (void)n.run_until([&] { return n.ex.stats().live_tasks == 0; }, seconds(30));
  }
  void begin() {
    mdns::config c{.seed = random::key{0x6d64, 6}};
    c.hostname = "box";
    c.on_link = [](void* ctx, io::ipv4_address a) noexcept {
      return static_cast<lab*>(ctx)->rh->net.interface().on_link(a);
    };
    mdns::ipv6_options o;
    o.addresses = [](void* ctx, std::span<io::ipv6_address> out) noexcept -> std::size_t {
      auto* t = static_cast<lab*>(ctx);
      if (t->fake6) {
        const std::size_t k = std::min(out.size(), t->fake6->size());
        std::copy_n(t->fake6->begin(), k, out.begin());
        return k;
      }
      return net::interface_ipv6_addresses(static_cast<net::stack*>(&t->rh->net), out);
    };
    o.on_link = [](void* ctx, const io::ipv6_address& a) noexcept {
      return static_cast<lab*>(ctx)->rh->net.ipv6_on_link(a);
    };
    r.emplace(
        rsock, n.ex, pool, [](void* ctx) noexcept { return static_cast<lab*>(ctx)->v4; }, o, this,
        c);
    n.ex.spawn(run(*r, run_stop.token()));
  }
  static task<void> run(responder6& r, io::cancel_token t) { co_await r.run(t); }
  bool serving(duration limit = seconds(20)) {
    return n.run_until([&] { return r->current() == mdns::state::serving; }, limit);
  }
  // After address_changed(): the responder leaves serving, then serves again.
  bool changed_and_serving() {
    return n.run_until([&] { return r->current() != mdns::state::serving; }, seconds(2)) &&
           serving();
  }
  void advance(duration d) {
    const instant end = n.w.now() + d;
    n.w.at(end, [] {});
    (void)n.run_until([&] { return n.w.now() >= end; }, d + seconds(1));
  }
  io::ipv6_address ll() { return rh->net.ipv6_link_local(); }
  io::ipv6_address qll() { return qh->net.ipv6_link_local(); }

  // Sends `m` about `qname` from the querier's socket `s` to `to`.
  void send(net::legacy::udp6_socket& s, const crafted& m, io::ipv6_endpoint to,
            const char* qname = "box.local") {
    bool done = false;
    n.ex.spawn(send_task(s, m, to, named(qname), &done));
    REQUIRE(n.run_until([&] { return done; }, seconds(5)));
  }
  static task<void> send_task(net::legacy::udp6_socket& s, crafted m, io::ipv6_endpoint to,
                              dns::name qn, bool* done) {
    fixed_buffer_pool<2048, 2> p;
    auto l = p.try_acquire();
    dns::writer w(l.spare());
    w.write_header({m.id, static_cast<std::uint16_t>(m.response ? dns::flag_qr | dns::flag_aa : 0),
                    static_cast<std::uint16_t>(m.qtype ? 1 : 0),
                    static_cast<std::uint16_t>(m.answers.size()),
                    static_cast<std::uint16_t>(m.authority.size()), 0});
    if (m.qtype)
      w.write_question(qn, *m.qtype, m.qclass);
    for (const auto& a : m.answers)
      w.write_record(qn, a.type, dns::class_in, a.ttl, a.rdata);
    for (const auto& a : m.authority)
      w.write_record(qn, a.type, dns::class_in, a.ttl, a.rdata);
    l.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await s.send_to(std::move(l), to);
    *done = true;
  }
  // Responses from the responder captured since index `from`.
  std::vector<message> responses(std::size_t from = 0) {
    std::vector<message> out;
    for (std::size_t i = from; i < q.got.size(); ++i)
      if (q.got[i].h.is_response() &&
          (q.got[i].from.address() == ll() ||
           q.got[i].from.address() == io::ipv6_address::mapped(addr(1)) ||
           (fake6 &&
            std::find(fake6->begin(), fake6->end(), q.got[i].from.address()) != fake6->end())))
        out.push_back(q.got[i]);
    return out;
  }

  network n;
  host_type* rh = nullptr;
  host_type* qh = nullptr;
  net::legacy::udp6_socket rsock;
  fixed_buffer_pool<2048, 16> pool;
  listener q;
  listener legacy;                  // a querier socket on another port, for legacy unicast
  io::cancel_source stop, run_stop; // the listeners', the responder's
  io::ipv4_address v4 = addr(1);
  std::optional<std::vector<io::ipv6_address>> fake6;
  std::optional<responder6> r;
};

const io::ipv6_endpoint group4{io::ipv6_address::mapped(mdns::group), mdns::port};
const io::ipv6_endpoint group6{mdns::group6, mdns::port};

bool has_record(const message& m, std::uint16_t type, const std::vector<std::byte>& rdata,
                int section) {
  return std::any_of(m.records.begin(), m.records.end(), [&](const rec& r) {
    return r.type == type && r.rdata == rdata && r.section == section;
  });
}
} // namespace

// --- probing and announcing on both families ---------------------------------------------------

TEST_CASE("mdns6: probes and announcements go to both groups and carry the A and AAAA records") {
  lab t;
  REQUIRE(t.serving());
  const auto a = bytes_of(addr(1));
  const auto aaaa = bytes_of(t.ll());
  std::size_t probes[2] = {}, announcements[2] = {};
  for (const auto& m : t.q.got) {
    const int fam = m.v4() ? 0 : 1;
    if (m.v4())
      CHECK(m.to == group4.address());
    else
      CHECK(m.to == mdns::group6);
    if (!m.h.is_response()) {
      ++probes[fam];
      REQUIRE(m.questions.size() == 1u);
      CHECK_EQ(m.questions[0].type, dns::type_any);
      CHECK(has_record(m, dns::type_a, a, 2));
      CHECK(has_record(m, dns::type_aaaa, aaaa, 2));
      CHECK_EQ(m.records.size(), 2u);
    } else {
      ++announcements[fam];
      CHECK(has_record(m, dns::type_a, a, 1));
      CHECK(has_record(m, dns::type_aaaa, aaaa, 1));
      for (const auto& r : m.records)
        CHECK_EQ(r.rclass, dns::class_in | mdns::cache_flush);
    }
  }
  CHECK_EQ(probes[0], 3u);
  CHECK_EQ(probes[1], 3u);
  CHECK_EQ(announcements[0], 2u);
  CHECK_EQ(announcements[1], 2u);
}

TEST_CASE("mdns6: with no IPv4 address the responder owns AAAA records only, over IPv6 only") {
  lab t(false);
  t.v4 = {};
  t.begin();
  REQUIRE(t.serving());
  for (const auto& m : t.q.got) {
    CHECK(!m.v4());
    CHECK_EQ(m.count(dns::type_a, 1) + m.count(dns::type_a, 2), 0u);
  }
  CHECK(!t.q.got.empty());
}

// --- answers --------------------------------------------------------------------------------

TEST_CASE("mdns6: an AAAA query over IPv6 gets the AAAA records with A and NSEC as additional "
          "data (RFC 6762 6.2), on ff02::fb") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2)); // past the announcements' rate limit
  const std::size_t mark = t.q.got.size();
  t.send(t.q.sock, {.qtype = dns::type_aaaa}, group6);
  t.advance(milliseconds(200));
  auto rs = t.responses(mark);
  REQUIRE(rs.size() == 1u);
  const message& m = rs[0];
  CHECK(!m.v4());
  CHECK(m.to == mdns::group6);
  CHECK(has_record(m, dns::type_aaaa, bytes_of(t.ll()), 1));
  CHECK_EQ(m.count(dns::type_aaaa, 1), 1u);
  CHECK_EQ(m.count(dns::type_a, 1), 0u);
  CHECK(has_record(m, dns::type_a, bytes_of(addr(1)), 3));
  CHECK_EQ(m.count(dns::type_nsec, 3), 1u);
  CHECK_EQ(m.h.ancount, 1u);
  CHECK_EQ(m.h.arcount, 2u);
}

TEST_CASE("mdns6: an A query over IPv4 gets the A record with the AAAA records as additional "
          "data, on 224.0.0.251") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  const std::size_t mark = t.q.got.size();
  t.send(t.q.sock, {.qtype = dns::type_a}, group4);
  t.advance(milliseconds(200));
  auto rs = t.responses(mark);
  REQUIRE(rs.size() == 1u);
  const message& m = rs[0];
  CHECK(m.v4());
  CHECK(m.to == group4.address());
  CHECK(has_record(m, dns::type_a, bytes_of(addr(1)), 1));
  CHECK(has_record(m, dns::type_aaaa, bytes_of(t.ll()), 3));
  CHECK_EQ(m.count(dns::type_aaaa, 1), 0u);
}

TEST_CASE("mdns6: the NSEC record for another type names both A and AAAA") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  const std::size_t mark = t.q.got.size();
  t.send(t.q.sock, {.qtype = dns::type_txt}, group6);
  t.advance(milliseconds(200));
  auto rs = t.responses(mark);
  REQUIRE(rs.size() == 1u);
  REQUIRE(rs[0].records.size() == 1u);
  const rec& nsec = rs[0].records[0];
  CHECK_EQ(nsec.type, dns::type_nsec);
  // Next name (our own, 11 bytes for "box.local"), then window 0, length 4, A and AAAA.
  const auto name = named("box.local");
  REQUIRE(nsec.rdata.size() == name.size + 6u);
  const std::byte* bm = nsec.rdata.data() + name.size;
  CHECK(bm[0] == std::byte{0});
  CHECK(bm[1] == std::byte{4});
  CHECK(bm[2] == std::byte{0x40});
  CHECK(bm[3] == std::byte{0});
  CHECK(bm[4] == std::byte{0});
  CHECK(bm[5] == std::byte{0x08});
}

TEST_CASE("mdns6: a known AAAA answer leaves only the other AAAA records in the answer "
          "(RFC 6762 7.1)") {
  const auto x = v6(0x2001, 1), y = v6(0x2001, 2);
  lab t(true, {x, y});
  REQUIRE(t.serving());
  t.advance(seconds(2));
  std::size_t mark = t.q.got.size();
  t.send(t.q.sock, {.qtype = dns::type_aaaa, .answers = {{dns::type_aaaa, 120, bytes_of(x)}}},
         group6);
  t.advance(milliseconds(200));
  auto rs = t.responses(mark);
  REQUIRE(rs.size() == 1u);
  CHECK(has_record(rs[0], dns::type_aaaa, bytes_of(y), 1));
  CHECK(!has_record(rs[0], dns::type_aaaa, bytes_of(x), 1));
  CHECK_EQ(rs[0].h.ancount, 1u);
  // Both known: nothing is sent.
  t.advance(seconds(2));
  mark = t.q.got.size();
  const auto before = t.r->stats().suppressed;
  t.send(t.q.sock,
         {.qtype = dns::type_aaaa,
          .answers = {{dns::type_aaaa, 120, bytes_of(x)}, {dns::type_aaaa, 120, bytes_of(y)}}},
         group6);
  t.advance(milliseconds(200));
  CHECK(t.responses(mark).empty());
  CHECK_EQ(t.r->stats().suppressed, before + 1);
}

TEST_CASE("mdns6: A and AAAA are rate-limited separately (RFC 6762 6)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  std::size_t mark = t.q.got.size();
  t.send(t.q.sock, {.qtype = dns::type_a}, group6);
  t.advance(milliseconds(100));
  t.send(t.q.sock, {.qtype = dns::type_aaaa}, group6);
  t.advance(milliseconds(100));
  auto rs = t.responses(mark);
  REQUIRE(rs.size() == 2u); // the AAAA answer is not held back by the A answer's second
  CHECK_EQ(rs[1].count(dns::type_aaaa, 1), 1u);
  mark = t.q.got.size();
  t.send(t.q.sock, {.qtype = dns::type_aaaa}, group6);
  t.advance(milliseconds(100));
  CHECK(t.responses(mark).empty()); // within the AAAA record's second
}

// --- conflicts, tie-breaks and goodbyes ---------------------------------------------------------

TEST_CASE("mdns6: a response claiming our name with another AAAA is a conflict: after probing "
          "the name is probed again, while probing it is renamed") {
  {
    lab t;
    REQUIRE(t.serving());
    t.send(t.q.sock,
           {.response = true, .answers = {{dns::type_aaaa, 120, bytes_of(v6(0x2001, 9))}}}, group6);
    t.advance(milliseconds(100));
    CHECK_EQ(t.r->stats().conflicts, 1u);
    CHECK(t.r->current() == mdns::state::probing);
    CHECK(std::strcmp(t.r->hostname(), "box") == 0);
  }
  {
    lab t;
    REQUIRE(t.n.run_until([&] { return t.r->stats().probes >= 1; }, seconds(5)));
    t.send(t.q.sock,
           {.response = true, .answers = {{dns::type_aaaa, 120, bytes_of(v6(0x2001, 9))}}}, group6);
    t.advance(milliseconds(100));
    CHECK(std::strcmp(t.r->hostname(), "box-2") == 0);
  }
  {
    // Over IPv4 too: an A record with another address, sent to 224.0.0.251.
    lab t;
    REQUIRE(t.serving());
    t.send(t.q.sock,
           {.response = true,
            .answers = {{dns::type_a, 120, bytes_of(io::ipv4_address::from_octets(10, 0, 0, 9))}}},
           group4);
    t.advance(milliseconds(100));
    CHECK_EQ(t.r->stats().conflicts, 1u);
  }
  {
    // Our own AAAA from another responder is no conflict.
    lab t;
    REQUIRE(t.serving());
    t.send(t.q.sock, {.response = true, .answers = {{dns::type_aaaa, 120, bytes_of(t.ll())}}},
           group6);
    t.advance(milliseconds(100));
    CHECK_EQ(t.r->stats().conflicts, 0u);
  }
}

TEST_CASE("mdns6: a record of our name of a type we do not own is no conflict (RFC 6762 9)") {
  {
    lab t(false); // IPv6 only: an A record of our name is someone else's business
    t.v4 = {};
    t.begin();
    REQUIRE(t.serving());
    t.send(t.q.sock,
           {.response = true,
            .answers = {{dns::type_a, 120, bytes_of(io::ipv4_address::from_octets(10, 0, 0, 9))}}},
           group6);
    t.advance(milliseconds(100));
    CHECK_EQ(t.r->stats().conflicts, 0u);
  }
  {
    lab t(true, {}); // IPv4 only, over the dual-stack socket: AAAA is not ours
    REQUIRE(t.serving());
    t.send(t.q.sock,
           {.response = true, .answers = {{dns::type_aaaa, 120, bytes_of(v6(0x2001, 9))}}}, group4);
    t.advance(milliseconds(100));
    CHECK_EQ(t.r->stats().conflicts, 0u);
    // ... and an AAAA query gets NSEC, whose bitmap names A only.
    t.advance(seconds(2));
    const std::size_t mark = t.q.got.size();
    t.send(t.q.sock, {.qtype = dns::type_aaaa}, group4);
    t.advance(milliseconds(200));
    auto rs = t.responses(mark);
    REQUIRE(rs.size() == 1u);
    REQUIRE(rs[0].records.size() == 1u);
    CHECK_EQ(rs[0].records[0].type, dns::type_nsec);
    const auto name = named("box.local");
    REQUIRE(rs[0].records[0].rdata.size() == name.size + 3u);
    CHECK(rs[0].records[0].rdata[name.size + 1] == std::byte{1}); // bitmap length
    CHECK(rs[0].records[0].rdata[name.size + 2] == std::byte{0x40});
  }
}

TEST_CASE("mdns6: the simultaneous-probe tie-break compares the sorted A and AAAA records "
          "(RFC 6762 8.2)") {
  const auto ours = v6(0x2001, 5);
  // The rival proposes our A and an AAAA: a later AAAA wins, an earlier one loses. Its
  // records are compared sorted (given out of order here): with ours and an earlier AAAA
  // the earlier one decides (we win); with ours and a later one, ours match and the rival
  // has one left over, so it wins. Identical sets: nobody loses.
  struct round {
    std::vector<out_rec> rival;
    bool we_lose;
  };
  const std::vector<round> rounds = {
      {{{dns::type_a, 120, bytes_of(addr(1))}, {dns::type_aaaa, 120, bytes_of(v6(0x2001, 6))}},
       true},
      {{{dns::type_a, 120, bytes_of(addr(1))}, {dns::type_aaaa, 120, bytes_of(v6(0x2001, 4))}},
       false},
      {{{dns::type_aaaa, 120, bytes_of(ours)},
        {dns::type_a, 120, bytes_of(addr(1))},
        {dns::type_aaaa, 120, bytes_of(v6(0x2001, 1))}},
       false},
      {{{dns::type_aaaa, 120, bytes_of(v6(0x2001, 7))},
        {dns::type_a, 120, bytes_of(addr(1))},
        {dns::type_aaaa, 120, bytes_of(ours)}},
       true},
      {{{dns::type_a, 120, bytes_of(addr(1))}, {dns::type_aaaa, 120, bytes_of(ours)}}, false},
  };
  for (const auto& rd : rounds) {
    lab t(true, {ours});
    REQUIRE(t.n.run_until([&] { return t.r->stats().probes >= 1; }, seconds(5)));
    t.send(t.q.sock, {.qtype = dns::type_any, .authority = rd.rival}, group6);
    t.advance(milliseconds(50));
    CHECK_EQ(t.r->stats().tiebreaks_lost, (rd.we_lose ? 1u : 0u));
  }
}

TEST_CASE("mdns6: losing every IPv6 address sends a goodbye for the AAAA records only, then "
          "the A record is announced alone") {
  const auto x = v6(0x2001, 1);
  lab t(true, {x});
  REQUIRE(t.serving());
  const std::size_t mark = t.q.got.size();
  t.fake6->clear();
  t.r->address_changed();
  REQUIRE(t.changed_and_serving());
  auto rs = t.responses(mark);
  REQUIRE(!rs.empty());
  // The first response is the goodbye: the AAAA with TTL 0, and no A. It goes to the IPv4
  // group alone: we have no IPv6 address to send it from.
  std::size_t goodbyes = 0;
  for (const auto& m : rs) {
    const bool goodbye =
        std::any_of(m.records.begin(), m.records.end(), [](const rec& r) { return r.ttl == 0; });
    if (!goodbye)
      continue;
    ++goodbyes;
    REQUIRE(m.records.size() == 1u);
    CHECK_EQ(m.records[0].type, dns::type_aaaa);
    CHECK(m.records[0].rdata == bytes_of(x));
    CHECK(m.v4());
  }
  CHECK_EQ(goodbyes, 1u);
  CHECK_EQ(t.r->stats().goodbyes, 1u);
  const message& last = rs.back();
  CHECK(has_record(last, dns::type_a, bytes_of(addr(1)), 1));
  CHECK_EQ(last.count(dns::type_aaaa, 1), 0u);
}

TEST_CASE("mdns6: losing the IPv4 address sends its goodbye over IPv6 only") {
  lab t(true, {v6(0x2001, 1)});
  REQUIRE(t.serving());
  const std::size_t mark = t.q.got.size();
  t.v4 = {};
  t.r->address_changed();
  REQUIRE(t.changed_and_serving());
  std::size_t goodbyes = 0;
  for (const auto& m : t.responses(mark))
    if (has_record(m, dns::type_a, bytes_of(addr(1)), 1)) {
      ++goodbyes;
      CHECK_EQ(m.records[0].ttl, 0u);
      CHECK(!m.v4());
    }
  CHECK_EQ(goodbyes, 1u);
}

TEST_CASE("mdns6: a stop with both families says goodbye to both groups") {
  lab t(true, {v6(0x2001, 1)});
  REQUIRE(t.serving());
  const std::size_t mark = t.q.got.size();
  t.run_stop.request_cancel();
  t.advance(milliseconds(100));
  CHECK_EQ(t.responses(mark).size(), 2u);
}

TEST_CASE("mdns6: a changed IPv6 address set is probed and announced again, without a goodbye") {
  lab t(true, {v6(0x2001, 1)});
  REQUIRE(t.serving());
  const std::size_t mark = t.q.got.size();
  t.fake6 = std::vector{v6(0x2001, 2)};
  t.r->address_changed();
  REQUIRE(t.changed_and_serving());
  CHECK_EQ(t.r->stats().goodbyes, 0u);
  auto rs = t.responses(mark);
  REQUIRE(!rs.empty());
  CHECK(has_record(rs.back(), dns::type_aaaa, bytes_of(v6(0x2001, 2)), 1));
}

namespace {
// What an observer with addresses_changed saw, in order: each state by name, each change as
// "host: the set; +gained; -lost", each list's addresses in its order, space-separated.
struct cause_log {
  std::vector<std::string> seen;
  void state(mdns::state s) {
    constexpr const char* names[] = {"waiting", "probing", "announcing", "serving"};
    seen.emplace_back(names[static_cast<int>(s)]);
  }
  static std::string text_of(const mdns::address_list& list) {
    std::string out;
    char text[46];
    if (!list.v4.is_any())
      out.append(text, io::format(list.v4, text));
    for (const io::ipv6_address& a : list.v6)
      out.append(out.empty() ? "" : " ").append(text, io::format(a, text));
    return out;
  }
  void change(const mdns::address_change& c, const char* hostname) {
    seen.push_back(std::string(hostname) + ": " + text_of(c.now) + "; +" + text_of(c.added) +
                   "; -" + text_of(c.lost));
  }
};
struct cause_observer {
  cause_log* log;
  void state_changed(mdns::state s, const char*) noexcept { log->state(s); }
  void addresses_changed(const mdns::address_change& c, const char* hostname) noexcept {
    log->change(c, hostname);
  }
};
using caused6 = mdns::responder<net::legacy::udp6_socket, exec::executor, cause_observer>;
task<void> run_caused(caused6& r, io::cancel_token t) { co_await r.run(t); }
// The responder's addresses, as a test sets them.
struct set_addresses {
  io::ipv4_address v4{};
  std::vector<io::ipv6_address> v6;
  bool overreport = false; // one test deliberately violates the callback count contract
};
} // namespace

TEST_CASE("mdns6: an observer is told the whole set of addresses after each change, with those "
          "gained and lost, before the state it causes") {
  network segment;
  host_type& h = segment.add_host(1);
  REQUIRE(h.net.join_group(mdns::group));
  REQUIRE(h.net.join_group6(mdns::group6));
  auto sock = net::legacy::udp6_bind(h.net, mdns::port);
  REQUIRE(sock.has_value());
  fixed_buffer_pool<2048, 16> pool;
  set_addresses now;
  cause_log log;
  mdns::config c{.seed = random::key{0x6d64, 7}};
  c.hostname = "box";
  c.address_poll = duration::zero(); // told by address_changed()
  mdns::ipv6_options o;
  o.addresses = [](void* ctx, std::span<io::ipv6_address> out) noexcept -> std::size_t {
    const auto& v6 = static_cast<set_addresses*>(ctx)->v6;
    const std::size_t k = std::min(out.size(), v6.size());
    std::copy_n(v6.begin(), k, out.begin());
    return static_cast<set_addresses*>(ctx)->overreport ? v6.size() : k;
  };
  caused6 r(
      *sock, segment.ex, pool,
      [](void* ctx) noexcept { return static_cast<set_addresses*>(ctx)->v4; }, o, &now, c,
      cause_observer{&log});
  io::cancel_source stop;
  segment.ex.spawn(run_caused(r, stop.token()));
  // Each change told, then time to probe, announce and serve (or wait).
  const auto change = [&](io::ipv4_address v4, std::vector<io::ipv6_address> v6,
                          bool overreport = false) {
    now.v4 = v4;
    now.v6 = std::move(v6);
    now.overreport = overreport;
    r.address_changed();
    (void)segment.run_until([] { return false; }, seconds(10));
  };
  change(addr(1), {});
  change(addr(1), {v6(0x2001, 3), v6(0x2001, 1)}); // two gained, listed in record order
  // Copy only four values, including a duplicate, but return five: the responder must clamp
  // before sorting and ignore the fifth value without reading or writing beyond the span.
  change(addr(1), {v6(0x2001, 4), v6(0x2001, 2), v6(0x2001, 3), v6(0x2001, 2), v6(0x2001, 5)},
         true);
  change(addr(1), {v6(0x2001, 2)}); // one gained, three lost at the same read
  change(addr(2), {v6(0x2001, 2)}); // a new IPv4 address: gained and lost
  change({}, {v6(0x2001, 2)});
  change({}, {});
  stop.request_cancel();
  (void)segment.run_until([&] { return segment.ex.stats().live_tasks == 0; }, seconds(30));
  const std::vector<std::string> round = {"probing", "announcing", "serving"};
  std::vector<std::string> want = {"box: 10.0.0.1; +10.0.0.1; -"};
  want.insert(want.end(), round.begin(), round.end());
  want.emplace_back("box: 10.0.0.1 2001:db8:0:1::1 2001:db8:0:1::3; +2001:db8:0:1::1 "
                    "2001:db8:0:1::3; -");
  want.insert(want.end(), round.begin(), round.end());
  want.emplace_back("box: 10.0.0.1 2001:db8:0:1::2 2001:db8:0:1::3 2001:db8:0:1::4; "
                    "+2001:db8:0:1::2 2001:db8:0:1::4; -2001:db8:0:1::1");
  want.insert(want.end(), round.begin(), round.end());
  want.emplace_back("box: 10.0.0.1 2001:db8:0:1::2; +; -2001:db8:0:1::3 2001:db8:0:1::4");
  want.insert(want.end(), round.begin(), round.end());
  want.emplace_back("box: 10.0.0.2 2001:db8:0:1::2; +10.0.0.2; -10.0.0.1");
  want.insert(want.end(), round.begin(), round.end());
  want.emplace_back("box: 2001:db8:0:1::2; +; -10.0.0.2");
  want.insert(want.end(), round.begin(), round.end());
  want.emplace_back("box: ; +; -2001:db8:0:1::2");
  want.emplace_back("waiting");
  CHECK_EQ(log.seen, want);
}

namespace {
// What an observer with probe_sent saw: each state by name, each probe as "probe R/N host",
// beside the probes the responder's stats counted at each.
struct probe_log {
  std::vector<std::string> seen;
  std::vector<std::uint64_t> counted;
  const mdns::responder_stats* stats = nullptr;
};
struct probe_observer {
  probe_log* log;
  void state_changed(mdns::state s, const char*) noexcept {
    constexpr const char* names[] = {"waiting", "probing", "announcing", "serving"};
    log->seen.emplace_back(names[static_cast<int>(s)]);
  }
  void probe_sent(unsigned round, unsigned rounds, const char* hostname) noexcept {
    log->seen.push_back("probe " + std::to_string(round) + "/" + std::to_string(rounds) + " " +
                        hostname);
    log->counted.push_back(log->stats->probes);
  }
};
using probed6 = mdns::responder<net::legacy::udp6_socket, exec::executor, probe_observer>;
task<void> run_probed(probed6& r, io::cancel_token t) { co_await r.run(t); }
} // namespace

TEST_CASE("mdns6: an observer with probe_sent is told of each probe sent, numbered, between "
          "probing and announcing") {
  network segment;
  host_type& h = segment.add_host(1);
  REQUIRE(h.net.join_group(mdns::group));
  REQUIRE(h.net.join_group6(mdns::group6));
  auto sock = net::legacy::udp6_bind(h.net, mdns::port);
  REQUIRE(sock.has_value());
  fixed_buffer_pool<2048, 16> pool;
  probe_log log;
  mdns::config c{.seed = random::key{0x6d64, 9}};
  c.hostname = "box";
  c.probes = 4; // not the default, so the count is the config's
  probed6 r(
      *sock, segment.ex, pool, [](void*) noexcept { return addr(1); }, mdns::ipv6_options{},
      nullptr, c, probe_observer{&log});
  log.stats = &r.stats();
  io::cancel_source stop;
  segment.ex.spawn(run_probed(r, stop.token()));
  (void)segment.run_until([] { return false; }, seconds(10));
  stop.request_cancel();
  (void)segment.run_until([&] { return segment.ex.stats().live_tasks == 0; }, seconds(30));
  const std::vector<std::string> want = {"probing",       "probe 1/4 box", "probe 2/4 box",
                                         "probe 3/4 box", "probe 4/4 box", "announcing",
                                         "serving"};
  CHECK_EQ(log.seen, want);
  CHECK_EQ(log.counted, (std::vector<std::uint64_t>{1, 2, 3, 4})); // told after it counts
}

TEST_CASE("mdns6: a probe whose send fails is not told to the observer; its round is sent "
          "again and told once") {
  network segment;
  host_type& h = segment.add_host(1);
  REQUIRE(h.net.join_group(mdns::group));
  REQUIRE(h.net.join_group6(mdns::group6));
  auto sock = net::legacy::udp6_bind(h.net, mdns::port);
  REQUIRE(sock.has_value());
  fixed_buffer_pool<2048, 2> pool;
  // One buffer held: the run takes the other for its receives, so the first probe finds
  // the pool empty and is not sent.
  std::vector<vtr::lease> held;
  held.push_back(pool.try_acquire());
  REQUIRE(pool.available() == 1u);
  probe_log log;
  mdns::config c{.seed = random::key{0x6d64, 9}};
  c.hostname = "box";
  c.probes = 4;
  probed6 r(
      *sock, segment.ex, pool, [](void*) noexcept { return addr(1); }, mdns::ipv6_options{},
      nullptr, c, probe_observer{&log});
  log.stats = &r.stats();
  io::cancel_source stop;
  segment.ex.spawn(run_probed(r, stop.token()));
  REQUIRE(segment.run_until([&] { return r.stats().send_failures != 0; }, seconds(2)));
  CHECK_EQ(r.stats().probes, 0u);
  held.clear(); // the buffers back: the next round's send goes out
  (void)segment.run_until([] { return false; }, seconds(10));
  stop.request_cancel();
  (void)segment.run_until([&] { return segment.ex.stats().live_tasks == 0; }, seconds(30));
  const std::vector<std::string> want = {"probing",       "probe 1/4 box", "probe 2/4 box",
                                         "probe 3/4 box", "probe 4/4 box", "announcing",
                                         "serving"};
  CHECK_EQ(log.seen, want);
  CHECK_EQ(log.counted, (std::vector<std::uint64_t>{1, 2, 3, 4}));
}

namespace {
// What an observer with waiting and waited saw, in order: "probing", "probe R/N" when a
// probe is told, "wait +T ms" (the deadline less the time it was told), "waited" and
// "announcing"; and each wait's deadline beside the time its waited() came.
struct wait_log {
  std::vector<std::string> seen;
  std::vector<instant> deadlines, ended;
  const exec::executor* clock = nullptr;
};
struct wait_observer {
  wait_log* log;
  void state_changed(mdns::state s, const char*) noexcept {
    if (s == mdns::state::probing || s == mdns::state::announcing)
      log->seen.emplace_back(s == mdns::state::probing ? "probing" : "announcing");
  }
  void probe_sent(unsigned round, unsigned rounds, const char*) noexcept {
    log->seen.push_back("probe " + std::to_string(round) + "/" + std::to_string(rounds));
  }
  void waiting(const mdns::wait& w) noexcept {
    CHECK(w.what == mdns::wait::on::probe_timer);
    log->seen.push_back("wait +" + std::to_string((w.until - log->clock->now()).ns / 1'000'000) +
                        " ms");
    log->deadlines.push_back(w.until);
  }
  void waited() noexcept {
    if (log->deadlines.size() > log->ended.size()) { // one is open
      log->seen.emplace_back("waited");
      log->ended.push_back(log->clock->now());
    }
  }
};
using waited6 = mdns::responder<net::legacy::udp6_socket, exec::executor, wait_observer>;
task<void> run_waited(waited6& r, io::cancel_token t) { co_await r.run(t); }
} // namespace

TEST_CASE("mdns6: an observer with waiting is told the probe interval after each probe, with "
          "the deadline at which the next step comes") {
  network segment;
  host_type& h = segment.add_host(1);
  REQUIRE(h.net.join_group(mdns::group));
  REQUIRE(h.net.join_group6(mdns::group6));
  auto sock = net::legacy::udp6_bind(h.net, mdns::port);
  REQUIRE(sock.has_value());
  fixed_buffer_pool<2048, 16> pool;
  wait_log log;
  log.clock = &segment.ex;
  mdns::config c{.seed = random::key{0x6d64, 9}};
  c.hostname = "box";
  c.probes = 3;
  c.probe_interval = milliseconds(180); // not the default, so the wait is the config's
  waited6 r(
      *sock, segment.ex, pool, [](void*) noexcept { return addr(1); }, mdns::ipv6_options{},
      nullptr, c, wait_observer{&log});
  io::cancel_source stop;
  segment.ex.spawn(run_waited(r, stop.token()));
  (void)segment.run_until([] { return false; }, seconds(10));
  stop.request_cancel();
  (void)segment.run_until([&] { return segment.ex.stats().live_tasks == 0; }, seconds(30));
  const std::vector<std::string> want = {
      "probing", "probe 1/3", "wait +180 ms", "waited", "probe 2/3", "wait +180 ms",
      "waited",  "probe 3/3", "wait +180 ms", "waited", "announcing"};
  CHECK_EQ(log.seen, want);
  // Each wait ends at its deadline: the timer the responder armed for its next step.
  REQUIRE(log.ended.size() == log.deadlines.size());
  CHECK_EQ(log.ended, log.deadlines);
}

TEST_CASE("mdns6: a probe whose send fails waits the probe interval too, and the observer is "
          "told that wait") {
  network segment;
  host_type& h = segment.add_host(1);
  REQUIRE(h.net.join_group(mdns::group));
  REQUIRE(h.net.join_group6(mdns::group6));
  auto sock = net::legacy::udp6_bind(h.net, mdns::port);
  REQUIRE(sock.has_value());
  fixed_buffer_pool<2048, 2> pool;
  // One buffer held: the run takes the other for its receives, so the first probe finds
  // the pool empty and is not sent.
  std::vector<vtr::lease> held;
  held.push_back(pool.try_acquire());
  wait_log log;
  log.clock = &segment.ex;
  mdns::config c{.seed = random::key{0x6d64, 9}};
  c.hostname = "box";
  c.probes = 2;
  c.probe_interval = milliseconds(180);
  waited6 r(
      *sock, segment.ex, pool, [](void*) noexcept { return addr(1); }, mdns::ipv6_options{},
      nullptr, c, wait_observer{&log});
  io::cancel_source stop;
  segment.ex.spawn(run_waited(r, stop.token()));
  REQUIRE(segment.run_until([&] { return r.stats().send_failures != 0; }, seconds(2)));
  held.clear();
  (void)segment.run_until([] { return false; }, seconds(10));
  stop.request_cancel();
  (void)segment.run_until([&] { return segment.ex.stats().live_tasks == 0; }, seconds(30));
  const std::vector<std::string> want = {
      "probing", "wait +180 ms", "waited",       "probe 1/2", "wait +180 ms",
      "waited",  "probe 2/2",    "wait +180 ms", "waited",    "announcing"};
  CHECK_EQ(log.seen, want);
  REQUIRE(log.ended.size() == log.deadlines.size());
  CHECK_EQ(log.ended, log.deadlines);
}

// --- unicast sources ------------------------------------------------------------------------

TEST_CASE("mdns6: a legacy unicast query from a link-local source is answered with its ID; one "
          "from an IPv6 source off the link is ignored (RFC 6762 5.5, 6.7, 11)") {
  lab t;
  // The responder's global address; the querier's is in another prefix, which it believes
  // on the link (/32) though the responder does not.
  REQUIRE(t.rh->net.add_ipv6_address(v6(0x2001, 1), 64));
  REQUIRE(t.qh->net.add_ipv6_address(io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 2, 0, 0, 0, 2),
                                     32));
  REQUIRE(t.serving());
  t.advance(seconds(3)); // DAD of both
  auto ls = net::legacy::udp6_bind(t.qh->net, 0);
  REQUIRE(ls.has_value());
  listener& legacy = t.legacy;
  legacy.sock = std::move(*ls);
  t.n.ex.spawn(listen(legacy, t.stop.token()));

  t.send(legacy.sock, {.id = 0x4242, .qtype = dns::type_aaaa}, {t.ll(), mdns::port});
  t.advance(milliseconds(200));
  REQUIRE(legacy.got.size() == 1u);
  const message& m = legacy.got[0];
  CHECK_EQ(m.h.id, 0x4242u);
  REQUIRE(m.questions.size() == 1u);
  CHECK_EQ(m.questions[0].type, dns::type_aaaa);
  REQUIRE(m.count(dns::type_aaaa, 1) >= 1u);
  for (const auto& r : m.records)
    CHECK(r.ttl <= 10u);

  const auto ignored = t.r->stats().ignored;
  t.send(legacy.sock, {.id = 0x4343, .qtype = dns::type_aaaa}, {v6(0x2001, 1), mdns::port});
  t.advance(seconds(1));
  CHECK_EQ(legacy.got.size(), 1u);
  CHECK_EQ(t.r->stats().ignored, ignored + 1);

  // Over IPv4, through the same dual-stack socket: from an on-link source, answered.
  t.send(legacy.sock, {.id = 0x4444, .qtype = dns::type_a},
         {io::ipv6_address::mapped(addr(1)), mdns::port});
  t.advance(milliseconds(500));
  REQUIRE(legacy.got.size() == 2u);
  CHECK_EQ(legacy.got[1].h.id, 0x4444u);
  CHECK(legacy.got[1].v4());
  CHECK(has_record(legacy.got[1], dns::type_a, bytes_of(addr(1)), 1));
}
