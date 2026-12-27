// DNS-SD in the mDNS responder (RFC 6763, decision 0044 step 2): the PTR, SRV, TXT and
// enumeration records of configured service instances, probed and announced with the
// host's records, browsed and resolved with the additional records RFC 6763 12 asks for,
// instance conflicts and renames, the tie-break on instance names, goodbyes. The native
// stack over IPv4 on a simulated segment; a querier host captures everything sent to 5353.
#include <vtr/net/testing/sim_network.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
using sd_responder = mdns::responder<net::legacy::udp_socket, exec::executor, mdns::no_observer,
                                     alloc::default_pool, 3>;

dns::name named(const char* s) {
  dns::name n;
  n.assign(s);
  return n;
}
// An instance name: one label (dots allowed), then the type.
dns::name instance(const char* label, const char* type) {
  dns::name t = named(type);
  dns::name n;
  const std::size_t len = std::strlen(label);
  n.bytes[0] = static_cast<std::uint8_t>(len);
  std::memcpy(n.bytes + 1, label, len);
  std::memcpy(n.bytes + 1 + len, t.bytes, t.size);
  n.size = 1 + len + t.size;
  return n;
}
std::vector<std::byte> bytes_of(const dns::name& n) {
  std::vector<std::byte> b(n.size);
  std::memcpy(b.data(), n.bytes, n.size);
  return b;
}
std::vector<std::byte> srv(std::uint16_t port, const char* target) {
  const dns::name t = named(target);
  std::vector<std::byte> b(6 + t.size);
  store_be16(b.data() + 4, port);
  std::memcpy(b.data() + 6, t.bytes, t.size);
  return b;
}
std::vector<std::byte> bytes_of(io::ipv4_address a) {
  std::vector<std::byte> b(4);
  store_be32(b.data(), a.value);
  return b;
}

struct rec {
  dns::name name;
  std::uint16_t type = 0, rclass = 0;
  std::uint32_t ttl = 0;
  std::vector<std::byte> rdata; // names in it are as sent (the responder does not compress)
  int section = 0;              // 1 answer, 2 authority, 3 additional
};
struct message {
  io::ipv4_endpoint from{};
  instant at{};
  dns::header h{};
  std::vector<dns::reader::question> questions;
  std::vector<rec> records;
  [[nodiscard]] const rec* find(const dns::name& n, std::uint16_t type, int section) const {
    for (const auto& r : records)
      if (equal(r.name, n) && r.type == type && r.section == section)
        return &r;
    return nullptr;
  }
  [[nodiscard]] std::size_t count(std::uint16_t type, int section) const {
    return static_cast<std::size_t>(
        std::count_if(records.begin(), records.end(),
                      [&](const rec& r) { return r.type == type && r.section == section; }));
  }
};

struct listener {
  net::legacy::udp_socket sock;
  fixed_buffer_pool<2048, 8> pool;
  std::vector<message> got;
};
task<void> listen(sim_network& n, listener& l, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await l.sock.receive_from(l.pool.try_acquire(), stop);
    if (!c.status)
      continue;
    message m;
    m.from = c.status->source;
    m.at = n.w.now();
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
    for (int s = 0; s < 3; ++s)
      for (unsigned i = 0; i < counts[s]; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        m.records.push_back(
            {rr.rname, rr.type, rr.rclass, rr.ttl, {rr.rdata.begin(), rr.rdata.end()}, s + 1});
      }
    l.got.push_back(std::move(m));
  }
}

struct out_rec {
  dns::name name;
  std::uint16_t type;
  std::uint32_t ttl;
  std::vector<std::byte> rdata;
  std::uint16_t rclass = dns::class_in;
};
struct crafted {
  std::uint16_t id = 0;
  bool response = false;
  std::vector<dns::reader::question> questions = {};
  std::vector<out_rec> answers = {}, authority = {};
  std::uint16_t flags = 0; // more header flags (TC)
};
task<void> send_task(net::legacy::udp_socket& s, crafted m, io::ipv4_endpoint to, bool* done) {
  fixed_buffer_pool<2048, 2> p;
  auto l = p.try_acquire();
  dns::writer w(l.spare());
  w.write_header(
      {m.id, static_cast<std::uint16_t>((m.response ? dns::flag_qr | dns::flag_aa : 0) | m.flags),
       static_cast<std::uint16_t>(m.questions.size()), static_cast<std::uint16_t>(m.answers.size()),
       static_cast<std::uint16_t>(m.authority.size()), 0});
  for (const auto& q : m.questions)
    w.write_question(q.qname, q.type, q.qclass);
  for (const auto& a : m.answers)
    w.write_record(a.name, a.type, a.rclass, a.ttl, a.rdata);
  for (const auto& a : m.authority)
    w.write_record(a.name, a.type, a.rclass, a.ttl, a.rdata);
  l.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await s.send_to(std::move(l), to);
  *done = true;
}

const std::byte web_txt[] = {std::byte{7},   std::byte{'p'}, std::byte{'a'}, std::byte{'t'},
                             std::byte{'h'}, std::byte{'='}, std::byte{'/'}, std::byte{'a'}};

// Host 1 runs the responder `host` ("box") with the services in `list`; host 2 is the
// querier.
struct lab {
  explicit lab(std::vector<mdns::service> list = {{"Web", "_http._tcp", 80, web_txt}},
               bool start = true, const char* host = "box")
      : services(std::move(list)) {
    rh = &n.add_host(1);
    qh = &n.add_host(2);
    for (auto* h : {rh, qh})
      REQUIRE(h->net.join_group(mdns::group));
    auto rs = net::legacy::udp_bind(rh->net, mdns::port);
    auto qs = net::legacy::udp_bind(qh->net, mdns::port);
    REQUIRE(rs.has_value());
    REQUIRE(qs.has_value());
    rsock = std::move(*rs);
    q.sock = std::move(*qs);
    mdns::config c{.seed = random::key{0x5d, 1}};
    c.hostname = host;
    c.on_link = &net::interface_on_link;
    r.emplace(rsock, n.ex, pool, &net::interface_address, static_cast<net::stack*>(&rh->net), c);
    ok = r->set_services(services);
    n.ex.spawn(listen(n, q, stop.token()));
    if (start && ok)
      n.ex.spawn(run(*r, rstop.token()));
  }
  ~lab() {
    rstop.request_cancel();
    advance(milliseconds(100));
    stop.request_cancel();
    (void)n.run_until([&] { return n.ex.stats().live_tasks == 0; }, seconds(30));
  }
  static task<void> run(sd_responder& r, io::cancel_token t) { co_await r.run(t); }
  bool serving() {
    return n.run_until([&] { return r->current() == mdns::state::serving; }, seconds(20));
  }
  void advance(duration d) {
    const instant end = n.w.now() + d;
    n.w.at(end, [] {});
    (void)n.run_until([&] { return n.w.now() >= end; }, d + seconds(1));
  }
  void send(const crafted& m, io::ipv4_endpoint to = {mdns::group, mdns::port}) {
    bool done = false;
    n.ex.spawn(send_task(q.sock, m, to, &done));
    REQUIRE(n.run_until([&] { return done; }, seconds(5)));
  }
  // Responses from the responder since index `from`.
  std::vector<message> responses(std::size_t from) {
    std::vector<message> out;
    for (std::size_t i = from; i < q.got.size(); ++i)
      if (q.got[i].h.is_response() && q.got[i].from.address() == addr(1))
        out.push_back(q.got[i]);
    return out;
  }
  // Sends a query and returns the responses within `wait`, with when it was sent.
  std::vector<message> ask(const crafted& m, duration wait = milliseconds(300)) {
    const std::size_t mark = q.got.size();
    sent_at = n.w.now();
    send(m);
    advance(wait);
    return responses(mark);
  }

  sim_network n;
  net::testing::sim_host* rh = nullptr;
  net::testing::sim_host* qh = nullptr;
  net::legacy::udp_socket rsock;
  fixed_buffer_pool<2048, 16> pool;
  std::vector<mdns::service> services;
  listener q;
  io::cancel_source stop, rstop;
  std::optional<sd_responder> r;
  bool ok = false;
  instant sent_at{};
};

dns::reader::question question(const char* name, std::uint16_t type) {
  return {named(name), type, dns::class_in};
}
dns::reader::question question(const dns::name& n, std::uint16_t type) {
  return {n, type, dns::class_in};
}
const dns::name web = instance("Web", "_http._tcp.local");
} // namespace

// --- probing and announcing ---------------------------------------------------------------------

TEST_CASE("mdns-sd: probes ask for the host and instance names and propose SRV and TXT; "
          "announcements carry PTR, SRV, TXT and the enumeration PTR") {
  lab t;
  REQUIRE(t.ok);
  REQUIRE(t.serving());
  std::size_t probes = 0, announcements = 0;
  for (const auto& m : t.q.got) {
    if (!m.h.is_response()) {
      ++probes;
      REQUIRE(m.questions.size() == 2u);
      CHECK(equal(m.questions[0].qname, named("box.local")));
      CHECK(equal(m.questions[1].qname, web));
      CHECK_EQ(m.questions[1].type, dns::type_any);
      const rec* s = m.find(web, dns::type_srv, 2);
      REQUIRE(s != nullptr);
      CHECK(s->rdata == srv(80, "box.local"));
      REQUIRE(m.find(web, dns::type_txt, 2) != nullptr);
      CHECK_EQ(m.count(dns::type_ptr, 2), 0u); // shared records are not probed
    } else {
      ++announcements;
      const rec* ptr = m.find(named("_http._tcp.local"), dns::type_ptr, 1);
      REQUIRE(ptr != nullptr);
      CHECK(ptr->rdata == bytes_of(web));
      CHECK_EQ(ptr->rclass, dns::class_in); // shared: no cache-flush bit
      CHECK_EQ(ptr->ttl, mdns::service_ttl);
      const rec* s = m.find(web, dns::type_srv, 1);
      REQUIRE(s != nullptr);
      CHECK_EQ(s->rclass, dns::class_in | mdns::cache_flush);
      CHECK_EQ(s->ttl, 120u);
      const rec* txt = m.find(web, dns::type_txt, 1);
      REQUIRE(txt != nullptr);
      CHECK(txt->rdata == std::vector<std::byte>(std::begin(web_txt), std::end(web_txt)));
      CHECK_EQ(txt->rclass, dns::class_in | mdns::cache_flush);
      const rec* e = m.find(named("_services._dns-sd._udp.local"), dns::type_ptr, 1);
      REQUIRE(e != nullptr);
      CHECK(e->rdata == bytes_of(named("_http._tcp.local")));
      CHECK_EQ(m.count(dns::type_a, 1), 1u);
    }
  }
  CHECK_EQ(probes, 3u);
  CHECK_EQ(announcements, 2u);
}

TEST_CASE("mdns-sd: the enumeration lists each service type once; an empty TXT is one empty "
          "string (RFC 6763 6.1, 9)") {
  lab t({{"Web", "_http._tcp", 80, {}},
         {"Admin", "_http._tcp", 8080, {}},
         {"Shell", "_ssh._tcp", 22, {}}});
  REQUIRE(t.ok);
  REQUIRE(t.serving());
  const message* ann = nullptr;
  for (const auto& m : t.q.got)
    if (m.h.is_response())
      ann = &m;
  REQUIRE(ann != nullptr);
  std::size_t enum_ptrs = 0;
  for (const auto& r : ann->records)
    if (r.type == dns::type_ptr && equal(r.name, named("_services._dns-sd._udp.local")))
      ++enum_ptrs;
  CHECK_EQ(enum_ptrs, 2u);
  CHECK_EQ(ann->count(dns::type_ptr, 1), 5u); // three instance PTRs, two enumeration PTRs
  const rec* txt = ann->find(instance("Admin", "_http._tcp.local"), dns::type_txt, 1);
  REQUIRE(txt != nullptr);
  CHECK(txt->rdata == std::vector<std::byte>{std::byte{0}});
}

TEST_CASE("mdns-sd: set_services refuses too many services, a label over 63 bytes, a "
          "missing type, and any change while the responder runs") {
  const std::string long_label(64, 'x');
  {
    lab t({{"a", "_http._tcp", 1, {}},
           {"b", "_http._tcp", 2, {}},
           {"c", "_http._tcp", 3, {}},
           {"d", "_http._tcp", 4, {}}},
          false);
    CHECK(!t.ok);
  }
  {
    lab t({{long_label.c_str(), "_http._tcp", 1, {}}}, false);
    CHECK(!t.ok);
  }
  {
    lab t({{"a", nullptr, 1, {}}}, false);
    CHECK(!t.ok);
  }
  {
    // While the responder runs, the set cannot change; after it stops, it can.
    lab t;
    REQUIRE(t.serving());
    const mdns::service other{"Other", "_http._tcp", 81, {}};
    CHECK(!t.r->set_services(std::span<const mdns::service>(&other, 1)));
    CHECK(std::strcmp(t.r->instance_name(0), "Web") == 0);
    t.rstop.request_cancel();
    t.advance(milliseconds(100));
    CHECK(t.r->set_services(std::span<const mdns::service>(&other, 1)));
    CHECK(std::strcmp(t.r->instance_name(0), "Other") == 0);
  }
}

TEST_CASE("mdns-sd: set_services refuses control characters in an instance label, a "
          "malformed service type, malformed TXT data and records too large for one message "
          "(RFC 6763 4.1.1, 6.1, 7)") {
  const std::byte bad_txt[] = {std::byte{3}, std::byte{'a'}};
  const std::byte two_strings[] = {std::byte{1}, std::byte{'a'}, std::byte{0}};
  std::vector<std::byte> big;
  while (big.size() < 1800) { // well-formed, but with the other records over 2048 bytes
    big.push_back(std::byte{99});
    big.insert(big.end(), 99, std::byte{'x'});
  }
  struct one {
    mdns::service s;
    bool accepted;
  };
  const one cases[] = {
      {{"Web\x01", "_http._tcp", 80, {}}, false},
      {{"Web\x7f", "_http._tcp", 80, {}}, false},
      {{"Wéb café", "_http._tcp", 80, {}}, true}, // UTF-8 is fine
      {{"Web", "http._tcp", 80, {}}, false},
      {{"Web", "_http._sctp", 80, {}}, false},
      {{"Web", "_http._tcpx", 80, {}}, false},
      {{"Web", "_http._udp", 80, {}}, true},
      {{"Web", "_http", 80, {}}, false},
      {{"Web", "_._tcp", 80, {}}, false},
      {{"Web", "_http_x._tcp", 80, {}}, false},
      {{"Web", "_abcdefghijklmno._udp", 80, {}}, true}, // 15 bytes
      {{"Web", "_abcdefghijklmnop._udp", 80, {}}, false},
      {{"Web", "_my-app2._tcp", 80, {}}, true},
      {{"Web", "_-http._tcp", 80, {}}, false},
      {{"Web", "_http-._tcp", 80, {}}, false},
      {{"Web", "_ht--tp._tcp", 80, {}}, false},
      {{"Web", "_8080._tcp", 80, {}}, false}, // no letter
      {{"Web", "_http._tcp", 80, bad_txt}, false},
      {{"Web", "_http._tcp", 80, two_strings}, true},
      {{"Web", "_http._tcp", 80, big}, false},
      {{"Web", "_http._tcp", 80, std::span<const std::byte>(big).first(1000)}, true},
  };
  for (const auto& c : cases) {
    lab t({c.s}, false);
    CHECK_EQ(t.ok, c.accepted);
  }
  // A one-label type is not read past its end (here, into a protocol label that follows).
  static const char one_label[] = "_http\0_tcp";
  lab t({{"Web", one_label, 80, {}}}, false);
  CHECK(!t.ok);
}

TEST_CASE("mdns-sd: a hostname of max_hostname bytes is probed and announced; one byte more is "
          "refused: run() returns and nothing is sent") {
  CHECK(!mdns::valid_hostname(nullptr));
  CHECK(!mdns::valid_hostname(""));
  const std::string longest(mdns::max_hostname, 'h'), over(mdns::max_hostname + 1, 'h');
  CHECK(mdns::valid_hostname(longest.c_str()));
  CHECK(!mdns::valid_hostname(over.c_str()));
  {
    lab t({}, true, longest.c_str());
    REQUIRE(t.serving());
    CHECK_EQ(std::string(t.r->hostname()), longest);
    const dns::name host = named((longest + ".local").c_str());
    const auto sent = t.responses(0);
    CHECK(
        std::ranges::any_of(sent, [&](const message& m) { return m.find(host, dns::type_a, 1); }));
  }
  lab t({}, true, over.c_str());
  t.advance(seconds(5));
  CHECK_EQ(std::string(t.r->hostname()), std::string());
  CHECK(t.r->current() == mdns::state::waiting_address);
  CHECK_EQ(t.q.got.size(), 0u); // not even a probe
}

TEST_CASE("mdns-sd: a hostname holds letters, digits and hyphens, no hyphen first or last "
          "(RFC 1123 2.1); an instance name may hold a space and a dot") {
  for (const char* good : {"box", "Box", "3com", "42", "a", "coffee-2", "a--b", "zZ09"})
    CHECK(mdns::valid_hostname(good));
  for (const char* bad : {"-box", "box-", "-", "a b", "a.b", "a_b", "box\n", "k\xc3\xbc", "@", "[",
                          "`", "{", "/", ":"})
    CHECK(!mdns::valid_hostname(bad));
  lab refused({}, true, "my box");
  refused.advance(seconds(5));
  CHECK_EQ(std::string(refused.r->hostname()), std::string());
  CHECK_EQ(refused.q.got.size(), 0u);
  lab t({{"Living room v1.2", "_http._tcp", 80, {}}});
  CHECK(t.ok);
  REQUIRE(t.serving());
  CHECK_EQ(std::string(t.r->instance_name(0)), std::string("Living room v1.2"));
}

// --- browsing and resolving
// -----------------------------------------------------------------------

TEST_CASE("mdns-sd: a browse (PTR query) is answered 20-120 ms later with the PTR, and SRV, TXT "
          "and A as additional data (RFC 6762 6, RFC 6763 12.1)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  auto rs = t.ask({.questions = {question("_http._tcp.local", dns::type_ptr)}});
  REQUIRE(rs.size() == 1u);
  const message& m = rs[0];
  CHECK(m.at - t.sent_at >= milliseconds(20));
  CHECK(m.at - t.sent_at <= milliseconds(125));
  const rec* ptr = m.find(named("_http._tcp.local"), dns::type_ptr, 1);
  REQUIRE(ptr != nullptr);
  CHECK(ptr->rdata == bytes_of(web));
  CHECK(m.find(web, dns::type_srv, 3) != nullptr);
  CHECK(m.find(web, dns::type_txt, 3) != nullptr);
  const rec* a = m.find(named("box.local"), dns::type_a, 3);
  REQUIRE(a != nullptr);
  CHECK(a->rdata == bytes_of(addr(1)));
  CHECK_EQ(m.h.ancount, 1u);
  CHECK_EQ(m.h.arcount, 3u);
}

TEST_CASE("mdns-sd: a service-type enumeration query gets the type PTR (RFC 6763 9)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  auto rs = t.ask({.questions = {question("_services._dns-sd._udp.local", dns::type_ptr)}});
  REQUIRE(rs.size() == 1u);
  const rec* e = rs[0].find(named("_services._dns-sd._udp.local"), dns::type_ptr, 1);
  REQUIRE(e != nullptr);
  CHECK(e->rdata == bytes_of(named("_http._tcp.local")));
  CHECK_EQ(rs[0].h.ancount, 1u);
}

TEST_CASE("mdns-sd: an SRV query is answered at once with the A record as additional data "
          "(RFC 6763 12.2); a TXT query with the TXT") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  auto rs = t.ask({.questions = {question(web, dns::type_srv)}});
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].at - t.sent_at < milliseconds(20));
  const rec* s = rs[0].find(web, dns::type_srv, 1);
  REQUIRE(s != nullptr);
  CHECK(s->rdata == srv(80, "box.local"));
  CHECK(rs[0].find(named("box.local"), dns::type_a, 3) != nullptr);
  CHECK(rs[0].find(web, dns::type_txt, 1) == nullptr);
  rs = t.ask({.questions = {question(web, dns::type_txt)}});
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].find(web, dns::type_txt, 1) != nullptr);
  CHECK_EQ(rs[0].h.ancount, 1u);
  CHECK_EQ(rs[0].h.arcount, 0u);
}

TEST_CASE("mdns-sd: a question for another type of an instance name gets an NSEC naming TXT "
          "and SRV (RFC 6762 6.1)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  auto rs = t.ask({.questions = {question(web, dns::type_a)}});
  REQUIRE(rs.size() == 1u);
  const rec* nsec = rs[0].find(web, dns::type_nsec, 1);
  REQUIRE(nsec != nullptr);
  REQUIRE(nsec->rdata.size() == web.size + 7u);
  const std::byte* bm = nsec->rdata.data() + web.size;
  CHECK(bm[0] == std::byte{0});
  CHECK(bm[1] == std::byte{5});
  CHECK(bm[4] == std::byte{0x80}); // TXT (16)
  CHECK(bm[6] == std::byte{0x40}); // SRV (33)
}

TEST_CASE("mdns-sd: a known PTR answer suppresses the browse answer, one with under half the "
          "TTL does not (RFC 6762 7.1)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  const auto before = t.r->stats().suppressed;
  auto rs = t.ask({.questions = {question("_http._tcp.local", dns::type_ptr)},
                   .answers = {{named("_http._tcp.local"), dns::type_ptr, 4500, bytes_of(web)}}});
  CHECK(rs.empty());
  CHECK_EQ(t.r->stats().suppressed, before + 1);
  rs = t.ask({.questions = {question("_http._tcp.local", dns::type_ptr)},
              .answers = {{named("_http._tcp.local"), dns::type_ptr, 2000, bytes_of(web)}}});
  CHECK_EQ(rs.size(), 1u);
  // A known SRV with our data takes the SRV out of an ANY answer, leaving the TXT.
  t.advance(seconds(2));
  rs = t.ask({.questions = {question(web, dns::type_any)},
              .answers = {{web, dns::type_srv, 120, srv(80, "box.local")}}});
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].find(web, dns::type_srv, 1) == nullptr);
  CHECK(rs[0].find(web, dns::type_txt, 1) != nullptr);
  // Known SRV and A records are not sent as additional data with a browse answer either
  // (RFC 6763 12); the TXT still is.
  t.advance(seconds(2));
  rs = t.ask({.questions = {question("_http._tcp.local", dns::type_ptr)},
              .answers = {{web, dns::type_srv, 120, srv(80, "box.local")},
                          {named("box.local"), dns::type_a, 120, bytes_of(addr(1))}}});
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].find(named("_http._tcp.local"), dns::type_ptr, 1) != nullptr);
  CHECK(rs[0].find(web, dns::type_srv, 3) == nullptr);
  CHECK(rs[0].find(named("box.local"), dns::type_a, 3) == nullptr);
  CHECK(rs[0].find(web, dns::type_txt, 3) != nullptr);
  CHECK_EQ(rs[0].h.arcount, 1u);
}

TEST_CASE("mdns-sd: a PTR answer is multicast at most once a second (RFC 6762 6)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  auto rs = t.ask({.questions = {question("_http._tcp.local", dns::type_ptr)}});
  CHECK_EQ(rs.size(), 1u);
  const auto limited = t.r->stats().rate_limited;
  rs = t.ask({.questions = {question("_http._tcp.local", dns::type_ptr)}});
  CHECK(rs.empty());
  CHECK_EQ(t.r->stats().rate_limited, limited + 1);
}

TEST_CASE("mdns-sd: a legacy unicast browse is answered at once with TTLs of at most 10 s") {
  lab t;
  REQUIRE(t.serving());
  auto ls = net::legacy::udp_bind(t.qh->net, 0);
  REQUIRE(ls.has_value());
  listener legacy{std::move(*ls), {}, {}};
  t.n.ex.spawn(listen(t.n, legacy, t.stop.token()));
  bool done = false;
  t.n.ex.spawn(send_task(legacy.sock,
                         {.id = 7, .questions = {question("_http._tcp.local", dns::type_ptr)}},
                         {mdns::group, mdns::port}, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(1)));
  t.advance(milliseconds(10));
  REQUIRE(legacy.got.size() == 1u);
  CHECK_EQ(legacy.got[0].h.id, 7u);
  CHECK(legacy.got[0].find(named("_http._tcp.local"), dns::type_ptr, 1) != nullptr);
  for (const auto& r : legacy.got[0].records)
    CHECK(r.ttl <= 10u);
  t.stop.request_cancel();
  t.advance(milliseconds(10));
}

// --- conflicts --------------------------------------------------------------------------------

TEST_CASE("mdns-sd: an SRV or TXT with other data for our instance renames it to Web (2) while "
          "probing, the host name stays; after probing it probes again (RFC 6762 8.1, 9)") {
  {
    lab t;
    REQUIRE(t.n.run_until([&] { return t.r->stats().probes >= 1; }, seconds(5)));
    t.send({.response = true, .answers = {{web, dns::type_srv, 120, srv(81, "other.local")}}});
    REQUIRE(t.serving());
    CHECK(std::strcmp(t.r->instance_name(0), "Web (2)") == 0);
    CHECK(std::strcmp(t.r->hostname(), "box") == 0);
    CHECK_EQ(t.r->stats().service_renames, 1u);
    // The new name is announced.
    const message& last = t.q.got.back();
    CHECK(last.find(instance("Web (2)", "_http._tcp.local"), dns::type_srv, 1) != nullptr);
  }
  {
    lab t;
    REQUIRE(t.serving());
    t.send({.response = true,
            .answers = {{web, dns::type_txt, 4500, {std::byte{1}, std::byte{'x'}}}}});
    t.advance(milliseconds(50));
    CHECK_EQ(t.r->stats().conflicts, 1u);
    CHECK(t.r->current() == mdns::state::probing);
    CHECK(std::strcmp(t.r->instance_name(0), "Web") == 0);
  }
  for (const auto& other : {srv(81, "box.local"), srv(80, "elsewhere.local")}) {
    // Another port alone, or another target alone, is other data.
    lab t;
    REQUIRE(t.serving());
    t.send({.response = true, .answers = {{web, dns::type_srv, 120, other}}});
    t.advance(milliseconds(50));
    CHECK_EQ(t.r->stats().conflicts, 1u);
  }
  {
    // Our own SRV data (case aside) from another responder is no conflict, and a shared PTR
    // from another host to another instance never is.
    lab t;
    REQUIRE(t.serving());
    t.send({.response = true,
            .answers = {{web, dns::type_srv, 120, srv(80, "BOX.local")},
                        {named("_http._tcp.local"), dns::type_ptr, 4500,
                         bytes_of(instance("Other", "_http._tcp.local"))}}});
    t.advance(milliseconds(50));
    CHECK_EQ(t.r->stats().conflicts, 0u);
  }
}

TEST_CASE("mdns-sd: a host rename moves the SRV target to the new host name") {
  lab t;
  REQUIRE(t.n.run_until([&] { return t.r->stats().probes >= 1; }, seconds(5)));
  t.send({.response = true,
          .answers = {{named("box.local"), dns::type_a, 120,
                       bytes_of(io::ipv4_address::from_octets(10, 0, 0, 9))}}});
  REQUIRE(t.serving());
  CHECK(std::strcmp(t.r->hostname(), "box-2") == 0);
  const rec* s = t.q.got.back().find(web, dns::type_srv, 1);
  REQUIRE(s != nullptr);
  CHECK(s->rdata == srv(80, "box-2.local"));
}

TEST_CASE("mdns-sd: the simultaneous-probe tie-break on an instance name compares TXT and SRV "
          "(RFC 6762 8.2)") {
  const auto own_txt = std::vector<std::byte>(std::begin(web_txt), std::end(web_txt));
  struct round {
    std::vector<out_rec> rival;
    bool we_lose;
  };
  const std::vector<round> rounds = {
      // Same TXT, an SRV with a later port: the rival wins.
      {{{web, dns::type_srv, 120, srv(81, "box.local")}, {web, dns::type_txt, 4500, own_txt}},
       true},
      // An earlier port: we win.
      {{{web, dns::type_srv, 120, srv(79, "box.local")}, {web, dns::type_txt, 4500, own_txt}},
       false},
      // A later TXT decides before the SRV is compared.
      {{{web, dns::type_srv, 120, srv(1, "box.local")},
        {web, dns::type_txt, 4500, {std::byte{7}, std::byte{'z'}}}},
       true},
      // Identical data: nobody loses.
      {{{web, dns::type_txt, 4500, own_txt}, {web, dns::type_srv, 120, srv(80, "box.local")}},
       false},
  };
  for (const auto& rd : rounds) {
    lab t;
    REQUIRE(t.n.run_until([&] { return t.r->stats().probes >= 1; }, seconds(5)));
    t.send({.questions = {question(web, dns::type_any)}, .authority = rd.rival});
    t.advance(milliseconds(20));
    CHECK_EQ(t.r->stats().tiebreaks_lost, (rd.we_lose ? 1u : 0u));
  }
}

TEST_CASE("mdns-sd: stopping sends goodbyes for the service records too (RFC 6762 10.1)") {
  lab t;
  REQUIRE(t.serving());
  const std::size_t mark = t.q.got.size();
  t.rstop.request_cancel();
  t.advance(milliseconds(100));
  auto rs = t.responses(mark);
  REQUIRE(rs.size() == 1u);
  const message& m = rs[0];
  CHECK(m.find(named("_http._tcp.local"), dns::type_ptr, 1) != nullptr);
  CHECK(m.find(web, dns::type_srv, 1) != nullptr);
  CHECK(m.find(web, dns::type_txt, 1) != nullptr);
  CHECK(m.find(named("_services._dns-sd._udp.local"), dns::type_ptr, 1) != nullptr);
  CHECK(m.find(named("box.local"), dns::type_a, 1) != nullptr);
  for (const auto& r : m.records)
    CHECK_EQ(r.ttl, 0u);
}

// --- a record of ours that another responder ends, or shortens
// ------------------------------------

namespace {
// The four kinds of service record of `web`, and the host's, each as another responder of this
// computer would send it.
std::vector<out_rec> records_of_web(std::uint32_t ttl) {
  return {{named("box.local"), dns::type_a, ttl, bytes_of(addr(1))},
          {named("_http._tcp.local"), dns::type_ptr, ttl, bytes_of(web)},
          {web, dns::type_srv, ttl, srv(80, "box.local")},
          {web, dns::type_txt, ttl, {std::begin(web_txt), std::end(web_txt)}},
          {named("_services._dns-sd._udp.local"), dns::type_ptr, ttl,
           bytes_of(named("_http._tcp.local"))}};
}
// No two of the messages are less than a second apart (RFC 6762 6).
bool a_second_apart(const std::vector<message>& all) {
  for (std::size_t i = 1; i < all.size(); ++i)
    if (all[i].at - all[i - 1].at < seconds(1))
      return false;
  return true;
}
} // namespace

TEST_CASE("mdns-sd: another responder's goodbye for any record of ours is answered within its "
          "second, and once more (RFC 6762 6.6, 10.1)") {
  for (const out_rec& gone : records_of_web(0)) {
    lab t;
    REQUIRE(t.serving());
    t.advance(seconds(3)); // nothing was sent for longer than a second
    const auto rs = t.ask({.response = true, .answers = {gone}}, seconds(5));
    REQUIRE(rs.size() == 2u);
    CHECK(rs[0].at - t.sent_at < milliseconds(100));
    CHECK(rs[1].at - rs[0].at >= seconds(1));
    for (const message& m : rs) {
      const rec* again = m.find(gone.name, gone.type, 1);
      REQUIRE(again != nullptr);
      CHECK(again->rdata == gone.rdata);
      CHECK(again->ttl >= 120u);
    }
    CHECK_EQ(t.r->stats().refreshed, 1u);
    CHECK_EQ(t.r->stats().conflicts, 0u);
  }
}

TEST_CASE("mdns-sd: a goodbye for our records while they are announced is answered too, a second "
          "after the last announcement (RFC 6762 6, 6.6)") {
  lab t;
  REQUIRE(t.n.run_until([&] { return t.r->stats().announcements == 2; }, seconds(20)));
  REQUIRE(t.r->current() == mdns::state::announcing);
  t.advance(milliseconds(300));
  const std::size_t mark = t.q.got.size();
  REQUIRE(mark != 0);
  const instant last = t.q.got.back().at;
  t.send({.response = true, .answers = records_of_web(0)});
  t.advance(seconds(5));
  const auto rs = t.responses(mark);
  REQUIRE(rs.size() == 2u);
  CHECK(rs[0].at - last >= seconds(1));
  CHECK(rs[0].at - last < milliseconds(1100));
  CHECK(a_second_apart(rs));
}

TEST_CASE("mdns-sd: a goodbye within a second of our own answer is answered later, not never "
          "(RFC 6762 6)") {
  // The host's record, and one of the service's: each keeps its own time.
  for (const dns::reader::question& asked :
       {question("box.local", dns::type_a), question(web, dns::type_txt)}) {
    lab t;
    REQUIRE(t.serving());
    t.advance(seconds(3));
    const std::size_t mark = t.q.got.size();
    REQUIRE(t.ask({.questions = {asked}}, milliseconds(300)).size() == 1u);
    t.send({.response = true, .answers = records_of_web(0)});
    t.advance(seconds(5));
    const auto rs = t.responses(mark);
    REQUIRE(rs.size() == 3u); // the answer, and the records twice
    CHECK(a_second_apart(rs));
    CHECK(rs[1].at - rs[0].at < milliseconds(1100));
  }
}

TEST_CASE("mdns-sd: records that cannot be announced again for want of a buffer are when there "
          "is one, a try each second") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(3));
  std::vector<lease> held;
  for (lease l = t.pool.try_acquire(); !l.empty() && held.size() < 16; l = t.pool.try_acquire())
    held.push_back(std::move(l));
  REQUIRE(t.pool.try_acquire().empty());
  const auto before = t.r->stats().send_failures;
  CHECK(t.ask({.response = true, .answers = records_of_web(0)}, milliseconds(3500)).empty());
  CHECK_EQ(t.r->stats().send_failures - before, 4u);
  const std::size_t mark = t.q.got.size();
  held.clear();
  t.advance(seconds(5));
  const auto rs = t.responses(mark);
  CHECK_EQ(rs.size(), 2u);
  CHECK(a_second_apart(rs));
}

TEST_CASE("mdns-sd: after a probe was answered, the next announcement waits a second from there "
          "(RFC 6762 6)") {
  lab t;
  REQUIRE(t.n.run_until([&] { return t.r->stats().announcements == 1; }, seconds(20)));
  t.advance(milliseconds(500));
  const std::size_t mark = t.q.got.size();
  t.send({.questions = {question("box.local", dns::type_any)},
          .authority = {{named("box.local"), dns::type_a, 120, bytes_of(addr(9))}}});
  t.advance(seconds(3));
  const auto rs = t.responses(mark);
  REQUIRE(rs.size() == 2u); // the defense, and the second announcement
  CHECK(rs[0].at - t.q.got[mark].at < milliseconds(50));
  CHECK(rs[1].at - rs[0].at >= seconds(1));
}

TEST_CASE("mdns-sd: goodbyes without an end get one announcement a second (RFC 6762 6)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(3));
  const std::size_t mark = t.q.got.size();
  for (int i = 0; i < 100; ++i) {
    t.send({.response = true, .answers = records_of_web(0)});
    t.advance(milliseconds(100));
  }
  t.advance(seconds(5));
  const auto rs = t.responses(mark);
  CHECK(rs.size() >= 10u);
  CHECK(rs.size() <= 13u);
  CHECK(a_second_apart(rs));
}

TEST_CASE("mdns-sd: a record of ours is announced again below half of its own time, and no other "
          "record is (RFC 6762 6.6)") {
  struct round {
    const char* what;
    out_rec seen;
    bool announced;
  };
  const auto txt = std::vector<std::byte>(std::begin(web_txt), std::end(web_txt));
  const dns::name http = named("_http._tcp.local");
  const std::vector<round> rounds = {
      {"A, half", {named("box.local"), dns::type_a, 60, bytes_of(addr(1))}, false},
      {"A, less", {named("box.local"), dns::type_a, 59, bytes_of(addr(1))}, true},
      {"SRV, half", {web, dns::type_srv, 60, srv(80, "box.local")}, false},
      {"SRV, less", {web, dns::type_srv, 59, srv(80, "box.local")}, true},
      {"TXT, half", {web, dns::type_txt, 2250, txt}, false},
      {"TXT, less", {web, dns::type_txt, 2249, txt}, true},
      {"PTR, half", {http, dns::type_ptr, 2250, bytes_of(web)}, false},
      {"PTR, less", {http, dns::type_ptr, 2249, bytes_of(web)}, true},
      {"another's instance",
       {http, dns::type_ptr, 0, bytes_of(instance("Lamp", "_http._tcp.local"))},
       false},
      {"another port", {web, dns::type_srv, 0, srv(81, "box.local")}, false},
      {"another address", {named("box.local"), dns::type_a, 0, bytes_of(addr(9))}, false},
      {"another class", {named("box.local"), dns::type_a, 0, bytes_of(addr(1)), 3}, false},
  };
  std::string wrong; // the rounds that did not go as they should
  for (const round& rd : rounds) {
    lab t;
    REQUIRE(t.serving());
    t.advance(seconds(3));
    const auto rs = t.ask({.response = true, .answers = {rd.seen}}, seconds(5));
    if (rs.size() != (rd.announced ? 2u : 0u) || t.r->stats().conflicts != 0)
      wrong += std::string(rd.what) + "; ";
  }
  CHECK_EQ(wrong, std::string());
}

TEST_CASE("mdns-sd: an instance label may hold dots; it is one label") {
  lab t({{"Living.room", "_http._tcp", 80, {}}});
  REQUIRE(t.ok);
  REQUIRE(t.serving());
  t.advance(seconds(2));
  auto rs = t.ask({.questions = {question("_http._tcp.local", dns::type_ptr)}});
  REQUIRE(rs.size() == 1u);
  const rec* ptr = rs[0].find(named("_http._tcp.local"), dns::type_ptr, 1);
  REQUIRE(ptr != nullptr);
  CHECK(ptr->rdata == bytes_of(instance("Living.room", "_http._tcp.local")));
  CHECK(ptr->rdata[0] == std::byte{11});
}

// --- review P9A (2026-12-11) ---------------------------------------------------------------------
namespace {
// A third host on the segment with its own 5353 listener.
listener& third_host(lab& t, std::optional<listener>& slot) {
  auto& h3 = t.n.add_host(3);
  REQUIRE(h3.net.join_group(mdns::group));
  auto s3 = net::legacy::udp_bind(h3.net, mdns::port);
  REQUIRE(s3.has_value());
  slot.emplace();
  slot->sock = std::move(*s3);
  t.n.ex.spawn(listen(t.n, *slot, t.stop.token()));
  return *slot;
}
std::size_t responses_in(const listener& l, std::size_t from) {
  std::size_t n = 0;
  for (std::size_t i = from; i < l.got.size(); ++i)
    n += l.got[i].h.is_response() && l.got[i].from.address() == addr(1);
  return n;
}
} // namespace

TEST_CASE("mdns-sd: two QU browses from two hosts in one deferral window both get the answer "
          "(RFC 6762 5.4, 6)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  std::optional<listener> slot;
  listener& q3 = third_host(t, slot);
  t.advance(milliseconds(50));
  const std::size_t mark2 = t.q.got.size(), mark3 = q3.got.size();
  const dns::reader::question qu{named("_http._tcp.local"), dns::type_ptr,
                                 static_cast<std::uint16_t>(dns::class_in | 0x8000)};
  t.send({.questions = {qu}});
  bool done = false;
  t.n.ex.spawn(send_task(q3.sock, {.questions = {qu}}, {mdns::group, mdns::port}, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(5)));
  t.advance(milliseconds(400));
  CHECK(responses_in(t.q, mark2) >= 1u);
  CHECK(responses_in(q3, mark3) >= 1u);
  t.stop.request_cancel();
  t.advance(milliseconds(10));
}

TEST_CASE("mdns-sd: known answers from another host do not take records out of a truncated "
          "query's planned answer (RFC 6762 7.2)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  std::optional<listener> slot;
  listener& q3 = third_host(t, slot);
  t.advance(milliseconds(50));
  const std::size_t mark = t.q.got.size();
  // Host 2's browse, truncated: its answer waits 400-500 ms for more known answers.
  t.send({.questions = {question("_http._tcp.local", dns::type_ptr)}, .flags = 0x0200 /* TC */});
  // Host 3 sends a continuation-shaped packet naming our PTR as known.
  bool done = false;
  t.n.ex.spawn(send_task(
      q3.sock, {.answers = {{named("_http._tcp.local"), dns::type_ptr, 4500, bytes_of(web)}}},
      {mdns::group, mdns::port}, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(5)));
  t.advance(milliseconds(600));
  const auto rs = t.responses(mark);
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].find(named("_http._tcp.local"), dns::type_ptr, 1) != nullptr);
  t.stop.request_cancel();
  t.advance(milliseconds(10));
}

TEST_CASE("mdns-sd: once two queriers' answers merge, one querier's known answers no longer take "
          "records out of it (RFC 6762 7.2)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  std::optional<listener> slot;
  listener& q3 = third_host(t, slot);
  t.advance(milliseconds(50));
  const std::size_t mark3 = q3.got.size();
  // Host 2's truncated browse, then host 3's browse merging into its answer.
  t.send({.questions = {question("_http._tcp.local", dns::type_ptr)}, .flags = 0x0200 /* TC */});
  bool done = false;
  t.n.ex.spawn(send_task(q3.sock, {.questions = {question("_http._tcp.local", dns::type_ptr)}},
                         {mdns::group, mdns::port}, &done));
  REQUIRE(t.n.run_until([&] { return done; }, seconds(5)));
  // Host 2's continuation: it knows the PTR; host 3 does not.
  t.send({.answers = {{named("_http._tcp.local"), dns::type_ptr, 4500, bytes_of(web)}}});
  t.advance(milliseconds(600));
  std::size_t with_ptr = 0;
  for (std::size_t i = mark3; i < q3.got.size(); ++i)
    with_ptr += q3.got[i].h.is_response() && q3.got[i].from.address() == addr(1) &&
                q3.got[i].find(named("_http._tcp.local"), dns::type_ptr, 1) != nullptr;
  CHECK_EQ(with_ptr, 1u);
  t.stop.request_cancel();
  t.advance(milliseconds(10));
}

TEST_CASE("mdns-sd: a probe for an instance name is answered inside the one-second limit") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  auto rs = t.ask({.questions = {question(web, dns::type_srv)}}); // the SRV multicast now
  REQUIRE(rs.size() == 1u);
  t.advance(milliseconds(300));
  rs = t.ask({.questions = {question(web, dns::type_any)},
              .authority = {{web, dns::type_srv, 120, srv(8080, "other.local")}}},
             milliseconds(10));
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].find(web, dns::type_srv, 1) != nullptr);
}

TEST_CASE("mdns-sd: probe answers are at least 250 ms apart (RFC 6762 6)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  const std::size_t mark = t.q.got.size();
  for (int i = 0; i < 10; ++i) {
    t.send({.questions = {question("box.local", dns::type_any)},
            .authority = {{named("box.local"), dns::type_a, 120, bytes_of(addr(7))}}});
    t.advance(milliseconds(10));
  }
  t.advance(milliseconds(100));
  CHECK_EQ(t.responses(mark).size(), 1u); // the first, at once
  // The next probe 250 ms after the answer is answered.
  t.advance(milliseconds(100));
  const std::size_t mark2 = t.q.got.size();
  t.send({.questions = {question("box.local", dns::type_any)},
          .authority = {{named("box.local"), dns::type_a, 120, bytes_of(addr(7))}}});
  t.advance(milliseconds(5));
  CHECK_EQ(t.responses(mark2).size(), 1u);
}

TEST_CASE("mdns-sd: a query whose authority section names none of the names it asks about is "
          "no probe: a browse with one is still deferred and limited to once a second") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  const crafted browse{.questions = {question("_http._tcp.local", dns::type_ptr)},
                       .authority = {{named("junk.local"), dns::type_a, 120, bytes_of(addr(7))}}};
  auto rs = t.ask(browse);
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].at - t.sent_at >= milliseconds(20));
  rs = t.ask(browse);
  CHECK(rs.empty());
  // Nor is a query for our host name whose authority section names another host.
  const crafted other{.questions = {question("box.local", dns::type_any)},
                      .authority = {{named("other.local"), dns::type_a, 120, bytes_of(addr(7))}}};
  rs = t.ask(other, milliseconds(10));
  CHECK_EQ(rs.size(), 1u);
  rs = t.ask(other, milliseconds(10)); // within a second of the last: limited
  CHECK(rs.empty());
}

TEST_CASE("mdns-sd: a browse planned while announcing is answered") {
  lab t;
  REQUIRE(t.n.run_until([&] { return t.r->current() == mdns::state::announcing; }, seconds(20)));
  t.advance(milliseconds(10)); // the first announcement is out; the next is a second later
  const std::size_t mark = t.q.got.size();
  const dns::reader::question qu{named("_http._tcp.local"), dns::type_ptr,
                                 static_cast<std::uint16_t>(dns::class_in | 0x8000)};
  t.send({.questions = {qu}});
  t.advance(milliseconds(150));
  REQUIRE(t.r->current() == mdns::state::announcing);
  const auto rs = t.responses(mark);
  REQUIRE(rs.size() == 1u);
  CHECK(rs[0].find(named("_http._tcp.local"), dns::type_ptr, 1) != nullptr);
}

namespace {
// TXT data of 300 bytes (two strings), its last byte `last`.
std::vector<std::byte> long_txt(char last) {
  std::vector<std::byte> b;
  b.push_back(std::byte{199});
  b.insert(b.end(), 199, std::byte{'a'});
  b.push_back(std::byte{99});
  b.insert(b.end(), 99, std::byte{'a'});
  b.back() = static_cast<std::byte>(last);
  return b;
}
} // namespace

TEST_CASE("mdns-sd: the instance tie-break compares TXT data of any length (RFC 6762 8.2)") {
  const std::vector<std::byte> own = long_txt('m');
  for (const char last : {'z', 'b'}) {
    lab t({{"Web", "_http._tcp", 80, own}});
    REQUIRE(t.ok);
    REQUIRE(t.n.run_until([&] { return t.r->stats().probes >= 1; }, seconds(5)));
    t.send({.questions = {question(web, dns::type_any)},
            .authority = {{web, dns::type_txt, 4500, long_txt(last)},
                          {web, dns::type_srv, 120, srv(80, "box.local")}}});
    t.advance(milliseconds(20));
    CHECK_EQ(t.r->stats().tiebreaks_lost, (last == 'z' ? 1u : 0u));
  }
}

TEST_CASE("mdns-sd: a record of our name in another class, or an address of the wrong size, is "
          "no conflict (RFC 6762 9)") {
  lab t;
  REQUIRE(t.serving());
  t.send({.response = true,
          .answers = {
              {named("box.local"), dns::type_a, 120, bytes_of(addr(9)), 3 /* CH */},
              {named("box.local"), dns::type_a, 120, {std::byte{10}, std::byte{0}, std::byte{0}}},
              {web, dns::type_srv, 120, srv(81, "box.local"), 3}}});
  t.advance(milliseconds(50));
  CHECK_EQ(t.r->stats().conflicts, 0u);
  // The same records in class IN (the cache-flush bit set) are.
  t.send({.response = true,
          .answers = {{named("box.local"), dns::type_a, 120, bytes_of(addr(9)),
                       static_cast<std::uint16_t>(dns::class_in | 0x8000)}}});
  t.advance(milliseconds(50));
  CHECK_EQ(t.r->stats().conflicts, 1u);
}

TEST_CASE("mdns-sd: an SRV with our port and target but another priority or weight is other "
          "data") {
  for (const std::size_t at : {std::size_t{0}, std::size_t{2}}) {
    lab t;
    REQUIRE(t.serving());
    auto other = srv(80, "box.local");
    other[at + 1] = std::byte{1}; // priority 1, or weight 1
    t.send({.response = true, .answers = {{web, dns::type_srv, 120, other}}});
    t.advance(milliseconds(50));
    CHECK_EQ(t.r->stats().conflicts, 1u);
  }
}

TEST_CASE("mdns-sd: a known TXT suppresses only with at least half its own TTL (4500 s)") {
  lab t;
  REQUIRE(t.serving());
  t.advance(seconds(2));
  const std::vector<std::byte> txt(std::begin(web_txt), std::end(web_txt));
  auto rs = t.ask(
      {.questions = {question(web, dns::type_txt)}, .answers = {{web, dns::type_txt, 2000, txt}}});
  REQUIRE(rs.size() == 1u); // 2000 s is under half of 4500
  CHECK(rs[0].find(web, dns::type_txt, 1) != nullptr);
  t.advance(seconds(2));
  rs = t.ask(
      {.questions = {question(web, dns::type_txt)}, .answers = {{web, dns::type_txt, 2300, txt}}});
  CHECK(rs.empty());
}

TEST_CASE("mdns-sd: a renamed instance label stays within 63 bytes and does not split a UTF-8 "
          "character (RFC 6763 4.1.1)") {
  struct round {
    std::string label;
    std::string renamed;
  };
  const std::string a58(58, 'a');
  const std::vector<round> rounds = {
      {std::string(63, 'a'), std::string(59, 'a') + " (2)"},
      // 58 bytes, then é (C3 A9) at 58-59, then "bc": a cut at 59 would split é.
      {a58 + "\xc3\xa9" + "bc", a58 + " (2)"},
  };
  for (const auto& rd : rounds) {
    lab t({{rd.label.c_str(), "_http._tcp", 80, web_txt}});
    REQUIRE(t.ok);
    REQUIRE(t.n.run_until([&] { return t.r->stats().probes >= 1; }, seconds(5)));
    t.send({.response = true,
            .answers = {{instance(rd.label.c_str(), "_http._tcp.local"), dns::type_srv, 120,
                         srv(81, "other.local")}}});
    REQUIRE(t.serving());
    CHECK(std::string(t.r->instance_name(0)) == rd.renamed);
  }
}
