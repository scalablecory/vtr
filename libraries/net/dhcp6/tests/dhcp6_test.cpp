// DHCPv6 client against scripted servers, each on the native stack, over a simulated
// segment; a raw router port sends the router advertisements whose flags choose the mode.
//
// Sections, in order (each opens with a "// --- " banner): the stateful exchange; the
// Solicit's timing and server choice; DAD and Decline; renewal, rebinding and expiry; the
// information-request mode; link return, stop and resources. `tools/check.py list "dhcp6:
// <words>"` finds a case by name.
#include <vtr/net/testing/sim_network.hpp>

#include <cstring>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
namespace v6 = vtr::ip::v6;
namespace icmp6 = vtr::ip::icmp6;

namespace {
using network = net::testing::basic_sim_network<net::testing::with_ipv6>;

const io::mac_address router_mac{{0x02, 0, 0, 0, 0, 0x99}};
const io::ipv6_address router_ll = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x99);
io::ipv6_address leased(std::uint16_t host) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0, host);
}
const io::ipv6_address dns1 = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x53);

// --- the scripted server --------------------------------------------------------------------
struct client_message {
  dhcp6::message_type type{};
  std::uint32_t xid = 0;
  std::vector<std::byte> client_id, server_id;
  bool has_ia = false, has_elapsed = false;
  std::uint32_t iaid = 0;
  io::ipv6_address address{}; // in the IA, if any
  std::uint16_t elapsed = 0;
  std::vector<std::uint16_t> oro;
  instant at{};
};
std::optional<client_message> parse_client(std::span<const std::byte> d) {
  if (d.size() < 4)
    return std::nullopt;
  client_message m;
  m.type = static_cast<dhcp6::message_type>(d[0]);
  m.xid = (std::uint32_t{std::to_integer<std::uint8_t>(d[1])} << 16) |
          (std::uint32_t{std::to_integer<std::uint8_t>(d[2])} << 8) |
          std::to_integer<std::uint8_t>(d[3]);
  const bool ok = dhcp6::detail::for_each_option(
      d.subspan(4), [&](std::uint16_t code, std::span<const std::byte> v) {
        switch (code) {
        case dhcp6::option::client_id:
          m.client_id.assign(v.begin(), v.end());
          break;
        case dhcp6::option::server_id:
          m.server_id.assign(v.begin(), v.end());
          break;
        case dhcp6::option::elapsed_time:
          m.has_elapsed = v.size() == 2;
          if (m.has_elapsed)
            m.elapsed = load_be16(v.data());
          break;
        case dhcp6::option::oro:
          for (std::size_t i = 0; i + 1 < v.size(); i += 2)
            m.oro.push_back(load_be16(v.data() + i));
          break;
        case dhcp6::option::ia_na:
          m.has_ia = v.size() >= 12;
          if (m.has_ia)
            m.iaid = load_be32(v.data());
          if (v.size() >= 40 && load_be16(v.data() + 12) == dhcp6::option::ia_addr)
            std::memcpy(m.address.bytes.data(), v.data() + 16, 16);
          break;
        default:
          break;
        }
      });
  if (!ok)
    return std::nullopt;
  return m;
}

struct server_script {
  bool silent = false;            // answers nothing
  unsigned ignore_solicits = 0;   // silence for the first N Solicits
  unsigned ignore_requests = 0;   // and Requests
  unsigned ignore_renews = 0;     // silence for the first N Renews
  unsigned ignore_rebinds = 0;    // and Rebinds
  unsigned no_binding_renews = 0; // NoBinding to the first N Renews
  bool withdraw_on_renew = false; // answer a Renew with the address at valid lifetime 0
  bool not_on_link = false;       // answer a Confirm with NotOnLink
  bool stop_after_bind = false;   // silence once a Request was answered
  bool wrong_client_id = false;   // answer with another client's identifier
  bool advertise_without_address = false;
  unsigned empty_replies = 0;    // answer the next N Requests with an IA that has no address
  bool renew_without_ia = false; // answer a Renew or Rebind with a Reply that has no IA_NA
  std::optional<io::ipv6_address> advertises, replies; // instead of a good address
  std::uint8_t preference = 0;
  std::uint32_t preferred = 60, valid = 120, t1 = 0, t2 = 0;
  std::uint16_t next_host = 0x50;
  std::optional<std::uint32_t> refresh_time, sol_max_rt;
  bool dns = true;
  bool bound = false;
  std::vector<client_message> log;
  [[nodiscard]] std::vector<const client_message*> of(dhcp6::message_type t) const {
    std::vector<const client_message*> r;
    for (const auto& m : log)
      if (m.type == t)
        r.push_back(&m);
    return r;
  }
  [[nodiscard]] std::size_t count(dhcp6::message_type t) const { return of(t).size(); }
};

struct reply_builder {
  std::vector<std::byte> out;
  explicit reply_builder(dhcp6::message_type t, std::uint32_t xid) {
    out = {static_cast<std::byte>(t), std::byte(static_cast<std::uint8_t>(xid >> 16)),
           std::byte(static_cast<std::uint8_t>(xid >> 8)),
           std::byte(static_cast<std::uint8_t>(xid))};
  }
  void opt(std::uint16_t code, std::span<const std::byte> v) {
    const std::size_t i = out.size();
    out.resize(i + 4 + v.size());
    store_be16(out.data() + i, code);
    store_be16(out.data() + i + 2, static_cast<std::uint16_t>(v.size()));
    if (!v.empty())
      std::memcpy(out.data() + i + 4, v.data(), v.size());
  }
  void u32(std::uint16_t code, std::uint32_t x) {
    std::byte b[4];
    store_be32(b, x);
    opt(code, b);
  }
  void status(std::uint16_t code, dhcp6::status s) {
    std::byte b[2];
    store_be16(b, static_cast<std::uint16_t>(s));
    opt(code, b);
  }
  // An IA_NA with one address (or none), or with a status code inside.
  void ia(std::uint32_t iaid, std::uint32_t t1, std::uint32_t t2, const io::ipv6_address* a,
          std::uint32_t pref, std::uint32_t valid, std::optional<dhcp6::status> st = {}) {
    std::vector<std::byte> v(12);
    store_be32(v.data(), iaid);
    store_be32(v.data() + 4, t1);
    store_be32(v.data() + 8, t2);
    if (a) {
      std::byte x[28];
      store_be16(x, dhcp6::option::ia_addr);
      store_be16(x + 2, 24);
      std::memcpy(x + 4, a->bytes.data(), 16);
      store_be32(x + 20, pref);
      store_be32(x + 24, valid);
      v.insert(v.end(), x, x + 28);
    }
    if (st) {
      std::byte x[6];
      store_be16(x, dhcp6::option::status_code);
      store_be16(x + 2, 2);
      store_be16(x + 4, static_cast<std::uint16_t>(*st));
      v.insert(v.end(), x, x + 6);
    }
    opt(dhcp6::option::ia_na, v);
  }
};

task<void> server(net::stack& st, server_script& sc, io::cancel_token stop) {
  auto sock = st.udp6_bind(dhcp6::server_port);
  VTR_ASSERT(st.join_group6(dhcp6::all_servers));
  const auto me = dhcp6::duid::from_mac(st.mac());
  fixed_buffer_pool<2048, 8> pool;
  while (!stop.requested()) {
    auto c = co_await sock.receive_from(pool.try_acquire(), stop);
    if (!c.status)
      break;
    auto m = parse_client(c.buffer.bytes());
    if (!m)
      continue;
    m->at = st.now();
    sc.log.push_back(*m);
    if (sc.silent || (sc.stop_after_bind && sc.bound))
      continue;
    const io::ipv6_address a = sc.advertises.value_or(leased(sc.next_host));
    const io::ipv6_address granted = sc.replies.value_or(m->address);
    std::optional<reply_builder> r;
    using mt = dhcp6::message_type;
    auto start = [&](mt t) {
      r.emplace(t, m->xid);
      std::vector<std::byte> cid = m->client_id;
      if (sc.wrong_client_id && !cid.empty())
        cid.back() ^= std::byte{1};
      r->opt(dhcp6::option::client_id, cid);
      r->opt(dhcp6::option::server_id, me.view());
      if (sc.dns)
        r->opt(dhcp6::option::dns_servers, std::as_bytes(std::span(dns1.bytes)));
    };
    switch (m->type) {
    case mt::solicit:
      if (sc.ignore_solicits > 0) {
        --sc.ignore_solicits;
        continue;
      }
      start(mt::advertise);
      if (sc.preference) {
        const std::byte p{sc.preference};
        r->opt(dhcp6::option::preference, std::span(&p, 1));
      }
      if (sc.sol_max_rt)
        r->u32(dhcp6::option::sol_max_rt, *sc.sol_max_rt);
      r->ia(m->iaid, sc.t1, sc.t2, sc.advertise_without_address ? nullptr : &a, sc.preferred,
            sc.valid);
      break;
    case mt::request:
      if (sc.ignore_requests > 0) {
        --sc.ignore_requests;
        continue;
      }
      start(mt::reply);
      r->ia(m->iaid, sc.t1, sc.t2, sc.empty_replies > 0 ? nullptr : &granted, sc.preferred,
            sc.valid);
      if (sc.empty_replies > 0)
        --sc.empty_replies;
      sc.bound = true;
      break;
    case mt::renew:
    case mt::rebind:
      if (m->type == mt::renew && sc.ignore_renews > 0) {
        --sc.ignore_renews;
        continue;
      }
      if (m->type == mt::rebind && sc.ignore_rebinds > 0) {
        --sc.ignore_rebinds;
        continue;
      }
      start(mt::reply);
      if (m->type == mt::renew && sc.no_binding_renews > 0) {
        --sc.no_binding_renews;
        r->ia(m->iaid, 0, 0, nullptr, 0, 0, dhcp6::status::no_binding);
      } else if (sc.withdraw_on_renew) {
        r->ia(m->iaid, 0, 0, &m->address, 0, 0);
      } else if (!sc.renew_without_ia) {
        r->ia(m->iaid, sc.t1, sc.t2, &m->address, sc.preferred, sc.valid);
      }
      break;
    case mt::confirm:
      start(mt::reply);
      r->status(dhcp6::option::status_code,
                sc.not_on_link ? dhcp6::status::not_on_link : dhcp6::status::success);
      break;
    case mt::information_request:
      start(mt::reply);
      if (sc.refresh_time)
        r->u32(dhcp6::option::information_refresh_time, *sc.refresh_time);
      break;
    case mt::release:
    case mt::decline:
      if (m->type == mt::decline)
        ++sc.next_host;
      start(mt::reply);
      r->status(dhcp6::option::status_code, dhcp6::status::success);
      break;
    default:
      continue;
    }
    auto out = pool.try_acquire();
    std::memcpy(out.append(static_cast<std::uint32_t>(r->out.size())).data(), r->out.data(),
                r->out.size());
    (void)co_await sock.send_to(std::move(out), c.status->source);
  }
}

// --- the router -------------------------------------------------------------------------------
// This router's advertisement and the server's Information-request Reply are mirrored in
// examples/hello-web/sim/ipv6_link.hpp: change both.
struct router {
  sim::packet_port port;
  fixed_buffer_pool<2048, 8> pool;
  explicit router(sim::ethernet_segment& seg) : port(seg, router_mac) {}
  // An unsolicited advertisement to all-nodes with the M and O flags (no prefixes, no
  // default router: the DHCPv6 exchange is on the link).
  void advertise(bool managed, bool other) {
    std::byte msg[16]{};
    msg[0] = std::byte{icmp6::type::router_advertisement};
    msg[5] = std::byte(static_cast<std::uint8_t>((managed ? 0x80 : 0) | (other ? 0x40 : 0)));
    const auto dst = io::ipv6_address::all_nodes();
    icmp6::seal(router_ll, dst, msg);
    auto l = pool.try_acquire();
    auto f = l.append(ethernet::header_size + v6::header_size + sizeof msg);
    ethernet::write(f, {io::mac_address::for_ipv6_multicast(dst), router_mac, ethernet::type_ipv6});
    v6::header h;
    h.payload_length = sizeof msg;
    h.next_header = v6::next::icmp6;
    h.hop_limit = 255;
    h.source = router_ll;
    h.destination = dst;
    v6::write(f.subspan(ethernet::header_size), h);
    std::memcpy(f.data() + ethernet::header_size + v6::header_size, msg, sizeof msg);
    (void)port.try_transmit(std::move(l));
  }
};

// --- the setup --------------------------------------------------------------------------------
using frame_set = vtr::testing::counting_frames;
struct test_frames {
  frame_set* set = nullptr;
  void* allocate(std::size_t n, std::size_t a = alloc::natural) noexcept {
    return set ? set->allocate(n, a) : alloc::default_pool::allocate(n, a);
  }
  void deallocate(void* p, std::size_t n, std::size_t a = alloc::natural) noexcept {
    if (set)
      set->deallocate(p, n, a);
    else
      alloc::default_pool::deallocate(p, n, a);
  }
};

// The stack's socket, whose receives throw once `*broken` is set.
struct breaking_socket : net::legacy::udp6_socket {
  bool* broken;
  auto receive_from(lease into, io::cancel_token until) {
    if (*broken)
      raise<io_failure>(errc::io_failure);
    return net::legacy::udp6_socket::receive_from(std::move(into), until);
  }
};

using client_type =
    dhcp6::client<breaking_socket, exec::executor, net::dhcp6_host_adapter, test_frames>;

struct lab {
  // `client_stack`, when given, changes the client's stack configuration.
  explicit lab(std::uint64_t seed = 1, void (*client_stack_cfg)(net::stack_config&) = nullptr)
      : n(seed), r(n.seg) {
    n.add_host(1); // a server
    n.configure = client_stack_cfg;
    n.add_host(2, false); // the client
    n.configure = nullptr;
  }
  void (*client_cfg)(dhcp6::config&) = nullptr; // the client's own settings, applied last
  network n;
  router r;
  server_script script, script2;
  io::cancel_source stop, client_stop;
  test_frames frames;
  fixed_buffer_pool<2048, 8> pool;
  bool client_done = false, client_threw = false, servers_done = false;
  bool broken = false; // the client's socket (breaking_socket)
  bool release_on_stop = true;
  dhcp6::client_stats last_stats{};          // when the client's run() had returned
  std::vector<net::v6::address_slot> at_end; // the client's addresses when `until` held
  net::stack& client_stack() { return n.hosts[1]->net; }

  task<void> run_client(client_type& c) {
    try {
      co_await c.run(client_stop.token());
    } catch (const io_failure&) {
      client_threw = true;
    }
    last_stats = c.stats();
    client_done = true;
  }
  task<void> run_servers(bool two) {
    if (two)
      n.ex.spawn(server(n.hosts[2]->net, script2, stop.token()));
    co_await server(n.hosts[0]->net, script, stop.token());
    servers_done = true;
  }

  // Runs the client with a router advertising (M, O) at 2 s, until `until` holds or
  // `limit` passes; `then` runs at that point (before the client stops). Returns
  // whether `until` held.
  template <class Until, class Then>
  bool scenario(bool managed, bool other, Until until, duration limit, Then then,
                bool two_servers = false) {
    if (two_servers)
      n.add_host(3);
    auto& cs = client_stack();
    auto opened = net::legacy::udp6_bind(cs, dhcp6::client_port);
    VTR_ASSERT(opened.has_value());
    breaking_socket sock{std::move(*opened), &broken};
    net::dhcp6_host_adapter host(cs);
    dhcp6::config cfg{.seed = {0x6468, 0x6336}};
    cfg.release_on_stop = release_on_stop;
    if (client_cfg)
      client_cfg(cfg);
    client_type c(sock, n.ex, host, cs.mac(), pool, cfg, frames);
    net::report_router_flags(cs, c);
    n.ex.spawn(run_servers(two_servers));
    n.ex.spawn(run_client(c));
    n.w.at(n.w.now() + seconds(2), [this, managed, other] { r.advertise(managed, other); });
    const bool ok = n.run_until([&] { return until(c, host); }, limit);
    for (const auto& s : cs.ipv6_addresses())
      if (s.state != net::v6::address_state::unused)
        at_end.push_back(s);
    then(c, host);
    client_stop.request_cancel();
    n.run_until([&] { return client_done; }, seconds(5));
    stop.request_cancel();
    n.run_until([&] { return servers_done; }, seconds(5));
    return ok && client_done;
  }
};

// The client stack's address `a` when the scenario's condition held (before the client
// stopped, which releases the lease), or null.
const net::v6::address_slot* slot(lab& t, const io::ipv6_address& a) {
  for (const auto& s : t.at_end)
    if (s.address == a)
      return &s;
  return nullptr;
}
bool preferred(lab& t, const io::ipv6_address& a) {
  const auto* s = slot(t, a);
  return s && s->state == net::v6::address_state::preferred;
}
// The same, now.
bool preferred_now(lab& t, const io::ipv6_address& a) {
  const auto* s = t.client_stack().find_ipv6_address(a);
  return s && s->state == net::v6::address_state::preferred;
}
} // namespace

// --- the stateful exchange --------------------------------------------------------------------

TEST_CASE("dhcp6: with the Managed flag, solicits, requests, binds the address after DAD and "
          "renews at T1") {
  lab t;
  bool was_preferred = false;
  instant bound_at{};
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        if (c.current() == dhcp6::state::bound && bound_at == instant{}) {
          bound_at = t.n.w.now();
          was_preferred = preferred_now(t, leased(0x50));
        }
        return t.script.count(dhcp6::message_type::renew) >= 2 &&
               c.current() == dhcp6::state::bound;
      },
      seconds(200), [](auto&, auto&) {}));
  CHECK(was_preferred);
  using mt = dhcp6::message_type;
  REQUIRE(t.script.count(mt::solicit) == 1u);
  REQUIRE(t.script.count(mt::request) == 1u);
  const auto& sol = *t.script.of(mt::solicit)[0];
  const auto& req = *t.script.of(mt::request)[0];
  const auto& ren = *t.script.of(mt::renew)[0];
  const auto me = dhcp6::duid::from_mac(t.client_stack().mac());
  const std::vector<std::byte> my_id(me.view().begin(), me.view().end());
  const auto srv = dhcp6::duid::from_mac(t.n.hosts[0]->net.mac());
  const std::vector<std::byte> srv_id(srv.view().begin(), srv.view().end());
  // RFC 8415 18.2.1: Client Identifier, an IA_NA, Elapsed Time (0 in the first message),
  // the ORO with SOL_MAX_RT; no Server Identifier.
  CHECK(sol.client_id == my_id);
  CHECK(sol.server_id.empty());
  CHECK(sol.has_ia);
  CHECK(sol.has_elapsed);
  CHECK_EQ(sol.elapsed, 0u);
  CHECK(std::ranges::find(sol.oro, dhcp6::option::sol_max_rt) != sol.oro.end());
  CHECK(std::ranges::find(sol.oro, dhcp6::option::dns_servers) != sol.oro.end());
  // 18.2.2: the server's identifier and the advertised address; a new transaction.
  CHECK(req.server_id == srv_id);
  CHECK(req.address == leased(0x50));
  CHECK(req.xid != sol.xid);
  // 18.2.4: Renew to the server, with its identifier and our address, at T1 (0.5 of the
  // 60 s preferred lifetime, T1 0 from the server).
  CHECK(ren.server_id == srv_id);
  CHECK(ren.address == leased(0x50));
  CHECK(ren.at - req.at >= seconds(30));
  CHECK(ren.at - req.at < seconds(31));
  CHECK(bound_at - req.at >= seconds(2)); // DAD's wait before use
}

TEST_CASE("dhcp6: the lease's DNS servers reach the host, and its T1 and T2 are the server's") {
  lab t;
  t.script.t1 = 10;
  t.script.t2 = 20;
  t.script.ignore_renews = 100;
  std::vector<io::ipv6_address> dns;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type&, net::dhcp6_host_adapter&) {
        return t.script.count(dhcp6::message_type::rebind) >= 1;
      },
      seconds(100),
      [&](client_type&, net::dhcp6_host_adapter& h) {
        dns.assign(h.dns().begin(), h.dns().end());
      }));
  REQUIRE(dns.size() == 1u);
  CHECK(dns[0] == dns1);
  const auto& req = *t.script.of(dhcp6::message_type::request)[0];
  const auto& ren = *t.script.of(dhcp6::message_type::renew)[0];
  const auto& reb = *t.script.of(dhcp6::message_type::rebind)[0];
  CHECK(ren.at - req.at >= seconds(10));
  CHECK(ren.at - req.at < seconds(11));
  CHECK(reb.at - req.at >= seconds(20));
  CHECK(reb.at - req.at < seconds(21));
  CHECK(reb.server_id.empty()); // 18.2.5: no Server Identifier
  CHECK(reb.address == leased(0x50));
}

// --- the Solicit's timing and server choice --------------------------------------------------

TEST_CASE("dhcp6: the first Solicit waits up to 1 s and its retransmissions back off from "
          "just over 1 s, doubling") {
  lab t;
  t.script.ignore_solicits = 4;
  instant flags_at{};
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(100), [](auto&, auto&) {}));
  flags_at = instant{} + seconds(2);
  const auto sols = t.script.of(dhcp6::message_type::solicit);
  REQUIRE(sols.size() >= 5u);
  // SOL_MAX_DELAY: within 1 s of the advertisement (it arrives at 2 s plus a link delay).
  CHECK(sols[0]->at - flags_at <= seconds(1) + milliseconds(1));
  // RT1 = IRT (1 + RAND), RAND in (0, 0.1] for the first Solicit (18.2.1).
  const duration rt1 = sols[1]->at - sols[0]->at;
  CHECK(rt1 > seconds(1));
  CHECK(rt1 <= milliseconds(1101));
  // RT = 2 RTprev + RAND RTprev, RAND in [-0.1, 0.1] (15).
  for (std::size_t i = 2; i < sols.size(); ++i) {
    const duration prev = sols[i - 1]->at - sols[i - 2]->at;
    const duration cur = sols[i]->at - sols[i - 1]->at;
    CHECK(cur.ns >= prev.ns * 19 / 10 - 1'000'000);
    CHECK(cur.ns <= prev.ns * 21 / 10 + 1'000'000);
  }
  // Elapsed Time counts centiseconds from the first Solicit (21.9).
  const auto e = sols[2]->elapsed;
  const auto expect = (sols[2]->at - sols[0]->at).ns / 10'000'000;
  CHECK(e >= expect - 1);
  CHECK(e <= expect + 1);
}

namespace {
duration longest_solicit_gap(const server_script& s) {
  const auto sols = s.of(dhcp6::message_type::solicit);
  duration longest{};
  for (std::size_t i = 1; i < sols.size(); ++i)
    longest = std::max(longest, sols[i]->at - sols[i - 1]->at);
  return longest;
}
} // namespace

TEST_CASE("dhcp6: the Solicit's backoff is capped at SOL_MAX_RT, 3600 s or a server's") {
  lab t;
  t.script.silent = true;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type&, net::dhcp6_host_adapter&) {
        return t.script.count(dhcp6::message_type::solicit) >= 14;
      },
      seconds(20000), [](auto&, auto&) {}));
  // 3600 s (7.6) with RAND at most 10%.
  CHECK(longest_solicit_gap(t.script) > seconds(3000));
  CHECK(longest_solicit_gap(t.script) <= seconds(3961));

  // An Advertise with SOL_MAX_RT 60 and no address: discarded as an offer, but its
  // SOL_MAX_RT is taken (18.2.9).
  lab u;
  u.script.advertise_without_address = true;
  u.script.sol_max_rt = 60;
  REQUIRE(u.scenario(
      true, false,
      [&](client_type&, net::dhcp6_host_adapter&) {
        return u.script.count(dhcp6::message_type::solicit) >= 12;
      },
      seconds(2000), [](auto&, auto&) {}));
  CHECK(longest_solicit_gap(u.script) > seconds(50));
  CHECK(longest_solicit_gap(u.script) <= seconds(67));
}

TEST_CASE("dhcp6: the Advertise with the highest preference over the first RT is chosen") {
  lab t;
  t.script.preference = 10;
  t.script2.preference = 200;
  t.script2.next_host = 0x60;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(30), [](auto&, auto&) {}, true));
  CHECK_EQ(t.script.count(dhcp6::message_type::request), 1u); // both see the multicast
  const auto& req = *t.script.of(dhcp6::message_type::request)[0];
  const auto srv2 = dhcp6::duid::from_mac(t.n.hosts[2]->net.mac());
  CHECK(req.server_id == std::vector<std::byte>(srv2.view().begin(), srv2.view().end()));
  CHECK(req.address == leased(0x60));
  CHECK(preferred(t, leased(0x60)));
  // Collected for the whole first RT (just over 1 s), not taken as it came.
  const auto& sol = *t.script.of(dhcp6::message_type::solicit)[0];
  CHECK(req.at - sol.at > seconds(1));
}

TEST_CASE("dhcp6: an Advertise with preference 255 is taken at once") {
  lab t;
  t.script.preference = 255;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(30), [](auto&, auto&) {}));
  const auto& sol = *t.script.of(dhcp6::message_type::solicit)[0];
  const auto& req = *t.script.of(dhcp6::message_type::request)[0];
  CHECK(req.at - sol.at < milliseconds(10));
}

TEST_CASE("dhcp6: an Advertise for another client, or without an address, is ignored") {
  for (int variant = 0; variant < 2; ++variant) {
    lab t;
    if (variant == 0)
      t.script.wrong_client_id = true;
    else
      t.script.advertise_without_address = true;
    std::uint64_t ignored = 0;
    CHECK(!t.scenario(
        true, false,
        [&](client_type& c, net::dhcp6_host_adapter&) {
          ignored = c.stats().ignored;
          return c.current() == dhcp6::state::requesting;
        },
        seconds(10), [](auto&, auto&) {}));
    CHECK_EQ(t.script.count(dhcp6::message_type::request), 0u);
    CHECK(t.script.count(dhcp6::message_type::solicit) >= 3u);
    CHECK(ignored >= 3u);
  }
}

// --- DAD and Decline --------------------------------------------------------------------------

TEST_CASE("dhcp6: an address DAD finds in use is declined and another solicited") {
  lab t;
  // The server's own stack holds the first address it hands out, and defends it.
  REQUIRE(t.n.hosts[0]->net.add_ipv6_address(leased(0x50), 64));
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        return c.current() == dhcp6::state::bound && c.current_lease().address == leased(0x51);
      },
      seconds(60), [](auto&, auto&) {}));
  const auto decl = t.script.of(dhcp6::message_type::decline);
  REQUIRE(decl.size() == 1u);
  CHECK(decl[0]->address == leased(0x50));
  CHECK(!decl[0]->server_id.empty()); // 18.2.8
  CHECK(slot(t, leased(0x50)) == nullptr);
  CHECK(preferred(t, leased(0x51)));
  // The Decline came at DAD's verdict, and the next Solicit after the failure wait.
  const auto sols = t.script.of(dhcp6::message_type::solicit);
  REQUIRE(sols.size() == 2u);
  CHECK(sols[1]->at - decl[0]->at >= seconds(10));
}

TEST_CASE("dhcp6: an address the host has no place for is released, not declined, and asked "
          "for again only after the failure wait") {
  lab t;
  t.n.run_until([] { return false; }, seconds(2)); // the link-local address is ready
  std::uint16_t filler = 0xf0;
  while (t.client_stack().add_ipv6_address(leased(filler), 64)) {
    ++filler;
    REQUIRE(filler < 0x120); // a table without an end would hang the test
  }
  bool was_bound = false;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        was_bound |= c.current() == dhcp6::state::bound;
        return t.script.count(dhcp6::message_type::solicit) >= 3;
      },
      seconds(60), [](auto&, auto&) {}));
  CHECK(!was_bound);
  CHECK_EQ(t.script.count(dhcp6::message_type::decline), 0u); // nobody uses the address
  const auto released = t.script.of(dhcp6::message_type::release);
  const auto sols = t.script.of(dhcp6::message_type::solicit);
  REQUIRE(released.size() == 2u);
  CHECK(released[0]->address == leased(0x50));
  CHECK(!released[0]->server_id.empty());
  CHECK(sols[1]->at - released[0]->at >= seconds(10));
  CHECK(sols[2]->at - released[1]->at >= seconds(10));
  CHECK_EQ(t.last_stats.address_refused, 2u);
  CHECK_EQ(t.last_stats.releases, 2u);
  CHECK_EQ(t.last_stats.declines, 0u);
}

TEST_CASE("dhcp6: a link's return while DAD checks the address does not skip the check") {
  lab t;
  REQUIRE(t.n.hosts[0]->net.add_ipv6_address(leased(0x50), 64)); // in use
  bool returned = false, bound_to_duplicate = false;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        if (!returned && c.current() == dhcp6::state::checking) {
          returned = true;
          c.link_changed(true);
        }
        const bool bound = c.current() == dhcp6::state::bound;
        bound_to_duplicate |= bound && c.current_lease().address == leased(0x50);
        return bound && c.current_lease().address == leased(0x51);
      },
      seconds(60), [](auto&, auto&) {}));
  CHECK_EQ(t.script.count(dhcp6::message_type::confirm), 1u);
  CHECK(!bound_to_duplicate);
  const auto declined = t.script.of(dhcp6::message_type::decline);
  REQUIRE(declined.size() == 1u);
  CHECK(declined[0]->address == leased(0x50));
}

TEST_CASE("dhcp6: a link's return during the Request solicits anew") {
  lab t;
  t.script.ignore_requests = 1;
  bool returned = false;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        if (!returned && t.script.count(dhcp6::message_type::request) == 1) {
          returned = true;
          c.link_changed(true);
        }
        return c.current() == dhcp6::state::bound;
      },
      seconds(60), [](auto&, auto&) {}));
  CHECK_EQ(t.script.count(dhcp6::message_type::solicit), 2u);
  CHECK_EQ(t.script.count(dhcp6::message_type::request), 2u);
}

// --- renewal, rebinding and expiry -------------------------------------------------------------

TEST_CASE("dhcp6: an unanswered Renew backs off from 10 s until T2, then a Rebind renews") {
  lab t;
  t.script.preferred = 200;
  t.script.valid = 400;
  t.script.ignore_renews = 100;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        return c.stats().rebinds >= 1 && c.current() == dhcp6::state::bound;
      },
      seconds(400), [](auto&, auto&) {}));
  const auto rens = t.script.of(dhcp6::message_type::renew);
  REQUIRE(rens.size() >= 3u);
  const duration rt1 = rens[1]->at - rens[0]->at;
  CHECK(rt1 >= seconds(9));
  CHECK(rt1 <= seconds(11));
  const auto& req = *t.script.of(dhcp6::message_type::request)[0];
  // No Renew at or after T2 (0.8 of 200 s).
  for (const auto* r : rens)
    CHECK(r->at - req.at < seconds(160));
  const auto& reb = *t.script.of(dhcp6::message_type::rebind)[0];
  CHECK(reb.at - req.at >= seconds(160));
  CHECK(preferred(t, leased(0x50)));
}

TEST_CASE("dhcp6: with no answer, the address goes at the end of its valid lifetime and the "
          "client solicits again") {
  lab t;
  t.script.stop_after_bind = true;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        return c.stats().expirations >= 1 && t.script.count(dhcp6::message_type::solicit) >= 2;
      },
      seconds(200), [](auto&, auto&) {}));
  CHECK(slot(t, leased(0x50)) == nullptr);
  const auto& req = *t.script.of(dhcp6::message_type::request)[0];
  const auto rebs = t.script.of(dhcp6::message_type::rebind);
  REQUIRE(!rebs.empty());
  CHECK(rebs.back()->at - req.at < seconds(120)); // none past the valid lifetime
}

TEST_CASE("dhcp6: a Reply to a Renew or Rebind without our IA is waited out as if none had come "
          "(RFC 8415 18.2.10.1)") {
  lab t;
  t.script.renew_without_ia = true;
  t.script.preferred = 300; // T1 at 150 s, T2 at 240 s
  t.script.valid = 600;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.stats().expirations >= 1; },
      seconds(700), [](auto&, auto&) {}));
  // 10 s, then doubling: at 150, 160, 180 and 220 s, then from 240 s on until 600 s.
  const auto renews = t.script.of(dhcp6::message_type::renew);
  const auto rebinds = t.script.of(dhcp6::message_type::rebind);
  REQUIRE(renews.size() >= 3u);
  CHECK(renews.size() <= 5u);
  CHECK(renews[1]->at - renews[0]->at >= seconds(9));
  CHECK(renews[2]->at - renews[1]->at >= seconds(17));
  REQUIRE(rebinds.size() >= 5u);
  CHECK(rebinds.size() <= 7u);
  CHECK(rebinds[1]->at - rebinds[0]->at >= seconds(9));
  CHECK_EQ(t.script.count(dhcp6::message_type::request), 1u);
}

TEST_CASE("dhcp6: after a Reply without our IA, the next Renew's answer renews the lease") {
  lab t;
  t.script.renew_without_ia = true;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        t.script.renew_without_ia = t.script.count(dhcp6::message_type::renew) == 0;
        return c.stats().replies >= 2;
      },
      seconds(100), [](auto&, auto&) {}));
  const auto renews = t.script.of(dhcp6::message_type::renew);
  REQUIRE(renews.size() == 2u);
  CHECK(renews[1]->at - renews[0]->at >= seconds(9));
  CHECK_EQ(t.script.count(dhcp6::message_type::rebind), 0u);
  CHECK(preferred(t, leased(0x50)));
}

namespace {
// Addresses that no host may have for its own (RFC 4291 2.5.2, 2.5.3, 2.5.5.2, 2.7), and a
// link-local one, which the host makes itself.
const io::ipv6_address unusable[] = {
    io::ipv6_address::any(),
    io::ipv6_address::loopback(),
    io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0xffff, 0x0a00, 1),
    io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 1),
    io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x50),
};
} // namespace

TEST_CASE("dhcp6: an Advertise of an address no host may have is ignored; another server's wins") {
  for (const auto& address : unusable) {
    lab t;
    t.script.advertises = address;
    t.script.preference = 200; // it would be chosen
    t.script2.next_host = 0x60;
    REQUIRE(t.scenario(
        true, false,
        [&](client_type& c, net::dhcp6_host_adapter&) {
          return c.current() == dhcp6::state::bound;
        },
        seconds(30), [](auto&, auto&) {}, true));
    CHECK(slot(t, leased(0x60)) != nullptr);
    CHECK_EQ(t.script2.count(dhcp6::message_type::solicit), 1u);
    CHECK_EQ(t.last_stats.no_addresses, 1u);
  }
}

TEST_CASE("dhcp6: a Reply that changes the address to one no host may have is no lease") {
  for (const auto& address : unusable) {
    lab t;
    t.script.replies = address;
    CHECK(!t.scenario(
        true, false, [&](client_type& c, net::dhcp6_host_adapter&) { return c.bound(); },
        seconds(60), [](auto&, auto&) {}));
    CHECK(t.script.count(dhcp6::message_type::request) >= 2u);
    CHECK(t.script.count(dhcp6::message_type::request) <= 6u); // `failure_wait` apart
  }
}

TEST_CASE("dhcp6: an address no host may have is passed over for a good one in the same IA") {
  for (const auto& address : unusable) {
    reply_builder both(dhcp6::message_type::reply, 1);
    std::byte ia[12 + 2 * 28]{};
    store_be32(ia, 1);
    const io::ipv6_address good = leased(0x50);
    std::size_t at = 12;
    for (const io::ipv6_address* each : {&address, &good}) {
      store_be16(ia + at, dhcp6::option::ia_addr);
      store_be16(ia + at + 2, 24);
      std::memcpy(ia + at + 4, each->bytes.data(), 16);
      store_be32(ia + at + 20, 60);
      store_be32(ia + at + 24, 120);
      at += 28;
    }
    both.opt(dhcp6::option::ia_na, ia);
    const auto parsed = dhcp6::parse(both.out, 1);
    REQUIRE(parsed.has_value());
    CHECK(parsed->has_ia);
    CHECK(parsed->has_address);
    CHECK(parsed->address == good);
  }
}

TEST_CASE("dhcp6: NoBinding to a Renew sends a Request, which restores the binding") {
  lab t;
  t.script.no_binding_renews = 1;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        return t.script.count(dhcp6::message_type::renew) >= 2 &&
               c.current() == dhcp6::state::bound;
      },
      seconds(200), [](auto&, auto&) {}));
  const auto reqs = t.script.of(dhcp6::message_type::request);
  REQUIRE(reqs.size() == 2u);
  CHECK(reqs[1]->address == leased(0x50));
  CHECK(reqs[1]->at > t.script.of(dhcp6::message_type::renew)[0]->at);
  CHECK_EQ(t.script.count(dhcp6::message_type::solicit), 1u);
  CHECK(preferred(t, leased(0x50)));
}

namespace {
// A server that has lost the binding (NoBinding) and then grants another address, .60,
// which it uses itself when `in_use`. Runs until the client is bound to `wanted`; `seen` is
// told at every step after the NoBinding.
template <class Seen>
bool rebinds_elsewhere(lab& t, bool in_use, const io::ipv6_address& wanted, Seen seen) {
  t.script.no_binding_renews = 1;
  if (in_use)
    VTR_ASSERT(t.n.hosts[0]->net.add_ipv6_address(leased(0x60), 64));
  return t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        if (t.script.count(dhcp6::message_type::decline) > 0)
          t.script.replies.reset();
        else if (t.script.count(dhcp6::message_type::renew) > 0)
          t.script.replies = leased(0x60);
        if (c.stats().no_binding > 0)
          seen(c);
        return c.current() == dhcp6::state::bound && c.current_lease().address == wanted;
      },
      seconds(200), [](auto&, auto&) {});
}
} // namespace

TEST_CASE("dhcp6: another address after NoBinding replaces the old one, and DAD checks it") {
  lab t;
  bool checked = false, both = false;
  REQUIRE(rebinds_elsewhere(t, false, leased(0x60), [&](client_type& c) {
    const bool has_old = t.client_stack().find_ipv6_address(leased(0x50)) != nullptr;
    const bool has_new = t.client_stack().find_ipv6_address(leased(0x60)) != nullptr;
    both |= has_old && has_new;
    checked |= has_new && c.current() == dhcp6::state::checking;
  }));
  CHECK(checked);
  CHECK(!both);
  CHECK(slot(t, leased(0x50)) == nullptr);
  CHECK(preferred(t, leased(0x60)));
  CHECK_EQ(t.last_stats.withdrawn, 1u);
}

TEST_CASE("dhcp6: another address after NoBinding that DAD finds in use is declined") {
  lab t;
  bool bound_to_duplicate = false;
  REQUIRE(rebinds_elsewhere(t, true, leased(0x51), [&](client_type& c) {
    bound_to_duplicate |=
        c.current() == dhcp6::state::bound && c.current_lease().address == leased(0x60);
  }));
  CHECK(!bound_to_duplicate);
  const auto declined = t.script.of(dhcp6::message_type::decline);
  REQUIRE(declined.size() == 1u);
  CHECK(declined[0]->address == leased(0x60));
  CHECK(slot(t, leased(0x60)) == nullptr);
}

TEST_CASE("dhcp6: a server that answers NoBinding and then grants nothing is asked at the "
          "failure wait's pace, and the address is used until its lifetime ends") {
  lab t; // T1 at 30 s, T2 at 48 s
  t.script.no_binding_renews = 1000;
  bool kept = true;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        if (c.current() == dhcp6::state::bound)
          t.script.empty_replies = 1000;
        if (c.stats().no_binding > 0)
          kept = kept && c.bound() && c.current_lease().address == leased(0x50);
        return t.script.count(dhcp6::message_type::rebind) >= 1;
      },
      seconds(100), [](auto&, auto&) {}));
  CHECK(kept);
  const auto renews = t.script.of(dhcp6::message_type::renew);
  REQUIRE(renews.size() >= 2u);
  CHECK(renews.size() <= 3u);
  for (std::size_t i = 1; i < renews.size(); ++i)
    CHECK(renews[i]->at - renews[i - 1]->at >= seconds(10));
  CHECK_EQ(t.last_stats.no_addresses, renews.size());
  CHECK(preferred(t, leased(0x50)));
}

TEST_CASE("dhcp6: a Reply giving the address a valid lifetime of 0 removes it") {
  lab t;
  t.script.withdraw_on_renew = true;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        return c.stats().withdrawn >= 1 && t.script.count(dhcp6::message_type::solicit) >= 2;
      },
      seconds(200), [](auto&, auto&) {}));
  CHECK(t.script.count(dhcp6::message_type::rebind) == 0u);
}

// --- the information-request mode --------------------------------------------------------------

TEST_CASE("dhcp6: with only the Other flag, an Information-request gets the DNS servers and is "
          "repeated after the refresh time, at least 600 s") {
  lab t;
  t.script.refresh_time = 100; // below IRT_MINIMUM
  std::vector<io::ipv6_address> dns;
  REQUIRE(t.scenario(
      false, true,
      [&](client_type&, net::dhcp6_host_adapter&) {
        return t.script.count(dhcp6::message_type::information_request) >= 2;
      },
      seconds(700),
      [&](client_type&, net::dhcp6_host_adapter& h) {
        dns.assign(h.dns().begin(), h.dns().end());
      }));
  REQUIRE(dns.size() == 1u);
  CHECK(dns[0] == dns1);
  CHECK_EQ(t.script.count(dhcp6::message_type::solicit), 0u);
  const auto irs = t.script.of(dhcp6::message_type::information_request);
  CHECK(irs[1]->at - irs[0]->at >= seconds(600));
  CHECK(irs[0]->server_id.empty());
  CHECK(!irs[0]->has_ia); // 18.2.6: no IA options
  CHECK(std::ranges::find(irs[0]->oro, dhcp6::option::information_refresh_time) !=
        irs[0]->oro.end());
  CHECK(std::ranges::find(irs[0]->oro, dhcp6::option::inf_max_rt) != irs[0]->oro.end());
}

TEST_CASE("dhcp6: without either flag the client sends nothing; an advertisement with M "
          "starts it") {
  lab t;
  t.n.w.at(instant{} + seconds(30), [] {}); // the world runs to its last event
  REQUIRE(t.scenario(
      false, false,
      [&](client_type&, net::dhcp6_host_adapter&) {
        return t.n.w.now() >= instant{} + seconds(30);
      },
      seconds(40), [](auto&, auto&) {}));
  CHECK(t.script.log.empty());

  lab u;
  u.n.w.at(instant{} + seconds(20), [&u] { u.r.advertise(true, false); });
  REQUIRE(u.scenario(
      false, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(60), [](auto&, auto&) {}));
  CHECK(u.script.of(dhcp6::message_type::solicit)[0]->at >= instant{} + seconds(20));
}

// --- link return, stop and resources -----------------------------------------------------------

TEST_CASE("dhcp6: on link return a bound client confirms; NotOnLink removes the address") {
  for (const bool off_link : {false, true}) {
    lab t;
    t.script.not_on_link = off_link;
    bool reported = false;
    REQUIRE(t.scenario(
        true, false,
        [&](client_type& c, net::dhcp6_host_adapter&) {
          if (c.current() == dhcp6::state::bound && !reported) {
            reported = true;
            c.link_changed(false);
            c.link_changed(true);
          }
          return t.script.count(dhcp6::message_type::confirm) >= 1 &&
                 c.current() != dhcp6::state::confirming && c.stats().replies >= 1 &&
                 t.n.w.now() >= t.script.of(dhcp6::message_type::confirm)[0]->at + seconds(1);
        },
        seconds(30), [](auto&, auto&) {}));
    const auto& cnf = *t.script.of(dhcp6::message_type::confirm)[0];
    CHECK(cnf.server_id.empty()); // 18.2.3
    CHECK(cnf.address == leased(0x50));
    CHECK_EQ(slot(t, leased(0x50)) == nullptr, off_link);
  }
}

TEST_CASE("dhcp6: a client told to start over drops its address and solicits, whatever it did") {
  for (const auto at : {dhcp6::state::requesting, dhcp6::state::checking, dhcp6::state::bound}) {
    lab t;
    bool told = false;
    REQUIRE(t.scenario(
        true, false,
        [&](client_type& c, net::dhcp6_host_adapter&) {
          if (c.current() == at && !told) {
            told = true;
            ++t.script.next_host; // another network's server
            c.start_over();
            return false;
          }
          return told && c.current() == dhcp6::state::bound;
        },
        seconds(30),
        [&](auto&, auto&) { CHECK_EQ(t.script.count(dhcp6::message_type::release), 0u); }));
    CHECK(slot(t, leased(0x50)) == nullptr);
    CHECK(preferred(t, leased(0x51)));
    CHECK_EQ(t.script.count(dhcp6::message_type::solicit), 2u);
    CHECK_EQ(t.script.count(dhcp6::message_type::confirm), 0u);
  }
}

TEST_CASE("dhcp6: an answer that has come already does not bring back a dropped address") {
  for (const auto question : {dhcp6::message_type::request, dhcp6::message_type::renew}) {
    bool taken = false;
    for (unsigned step = 0; !taken; ++step) { // each one from the question to its Reply's end
      lab t;
      unsigned steps = 0;
      instant told{};
      REQUIRE(t.scenario(
          true, false,
          [&](client_type& c, net::dhcp6_host_adapter&) {
            if (t.script.count(question) > 0 && steps++ == step) {
              taken = c.stats().replies > (question == dhcp6::message_type::renew ? 1 : 0);
              told = t.n.w.now();
              c.start_over();
            }
            return steps > step && t.n.w.now() >= told + milliseconds(10);
          },
          seconds(100), [](auto&, auto&) {}));
      CHECK(slot(t, leased(0x50)) == nullptr);
      CHECK_EQ(t.script.count(question), 1u);
    }
  }
}

TEST_CASE("dhcp6: on link return, or told to start over, an information-only client asks again "
          "at once") {
  for (const bool link : {true, false}) {
    lab t;
    bool reported = false;
    REQUIRE(t.scenario(
        false, true,
        [&](client_type& c, net::dhcp6_host_adapter&) {
          if (c.stats().replies >= 1 && !reported) {
            reported = true;
            link ? c.link_changed(true) : c.start_over();
          }
          return t.script.count(dhcp6::message_type::information_request) >= 2;
        },
        seconds(60), [](auto&, auto&) {}));
    const auto irs = t.script.of(dhcp6::message_type::information_request);
    CHECK(irs[1]->at - irs[0]->at < seconds(2)); // not the 86400 s refresh
  }
}

TEST_CASE("dhcp6: stopping sends a Release and removes the address") {
  lab t;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(30), [](auto&, auto&) {}));
  const auto rel = t.script.of(dhcp6::message_type::release);
  REQUIRE(rel.size() == 1u);
  CHECK(rel[0]->address == leased(0x50));
  CHECK(!rel[0]->server_id.empty()); // 18.2.7
  CHECK(preferred(t, leased(0x50)));
  CHECK(t.client_stack().find_ipv6_address(leased(0x50)) == nullptr);

  lab u;
  u.release_on_stop = false;
  REQUIRE(u.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(30), [](auto&, auto&) {}));
  CHECK_EQ(u.script.count(dhcp6::message_type::release), 0u);
  CHECK(u.client_stack().find_ipv6_address(leased(0x50)) == nullptr);
}

TEST_CASE("dhcp6: a Release that could not be sent is not counted as one") {
  lab t;
  std::vector<lease> held;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(30),
      [&](auto&, auto&) {
        for (auto next = t.pool.try_acquire(); !next.empty(); next = t.pool.try_acquire())
          held.push_back(std::move(next));
      }));
  CHECK_EQ(t.script.count(dhcp6::message_type::release), 0u);
  CHECK_EQ(t.last_stats.releases, 0u);
  CHECK_EQ(t.last_stats.send_no_buffer, 1u);
  CHECK(t.client_stack().find_ipv6_address(leased(0x50)) == nullptr);
}

TEST_CASE("dhcp6: an exception that ends the client removes its address first") {
  lab t;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        t.broken = c.bound(); // the Renew's receive throws
        return t.client_done;
      },
      seconds(100), [](auto&, auto&) {}));
  CHECK(t.client_threw);
  CHECK_EQ(t.last_stats.renews, 1u);
  CHECK(t.client_stack().find_ipv6_address(leased(0x50)) == nullptr);
  CHECK_EQ(t.script.count(dhcp6::message_type::release), 0u);
}

TEST_CASE("dhcp6: a Request unanswered REQ_MAX_RC times is given up; after the failure wait "
          "the client solicits again") {
  lab t;
  t.script.ignore_requests = 10;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) { return c.current() == dhcp6::state::bound; },
      seconds(200), [](auto&, auto&) {}));
  const auto reqs = t.script.of(dhcp6::message_type::request);
  const auto sols = t.script.of(dhcp6::message_type::solicit);
  REQUIRE(reqs.size() == 11u);
  REQUIRE(sols.size() == 2u);
  CHECK(reqs[9]->xid == reqs[0]->xid); // one exchange of ten transmissions
  CHECK(reqs[10]->xid != reqs[0]->xid);
  // Backoff from 1 s capped at REQ_MAX_RT 30 s (+10%), and the last RT waited out.
  for (std::size_t i = 1; i < 10; ++i)
    CHECK(reqs[i]->at - reqs[i - 1]->at <= seconds(33));
  CHECK(sols[1]->at - reqs[9]->at >= seconds(10) + seconds(27));
}

TEST_CASE("dhcp6: with the buffer pool empty, each attempt is waited out, not spun on") {
  lab t;
  std::vector<lease> held;
  for (auto l = t.pool.try_acquire(); !l.empty(); l = t.pool.try_acquire())
    held.push_back(std::move(l));
  t.n.w.at(instant{} + seconds(30), [&held] { held.clear(); });
  std::uint64_t no_buffer = 0;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        no_buffer = c.stats().receive_no_buffer;
        return c.current() == dhcp6::state::bound;
      },
      seconds(100), [](auto&, auto&) {}));
  // Retransmissions at 1, 2, 4, 8 s... in the 28 s without buffers: a handful, not a spin.
  CHECK(no_buffer >= 3u);
  CHECK(no_buffer <= 6u);
  CHECK_EQ(t.last_stats.send_no_buffer, no_buffer); // each found the pool empty twice
  CHECK(t.script.of(dhcp6::message_type::solicit)[0]->at >= instant{} + seconds(30));
}

TEST_CASE("dhcp6: a one-second preferred lifetime with T1 and T2 of 0 refreshes once a second "
          "at most, not in a loop (RFC 8415 14.2, 21.4)") {
  lab t;
  t.script.preferred = 1;
  t.script.valid = 120;
  std::size_t refreshes = 0;
  (void)t.scenario(
      true, false,
      [&](client_type&, net::dhcp6_host_adapter&) {
        const auto reqs = t.script.of(dhcp6::message_type::request);
        refreshes = t.script.count(dhcp6::message_type::renew) +
                    t.script.count(dhcp6::message_type::rebind);
        return refreshes > 1000 || (!reqs.empty() && t.n.w.now() - reqs[0]->at >= seconds(12));
      },
      seconds(60), [](auto&, auto&) {});
  CHECK(refreshes >= 5u);
  CHECK(refreshes <= 12u);
  const auto rens = t.script.of(dhcp6::message_type::renew);
  for (std::size_t i = 1; i < rens.size(); ++i)
    CHECK(rens[i]->at - rens[i - 1]->at >= milliseconds(900));
}

TEST_CASE("dhcp6: transmissions are rate limited (RFC 8415 14.1)") {
  lab t;
  t.client_cfg = [](dhcp6::config& c) {
    c.rate_limit = 2; // two at once, then one per 10 s
    c.rate_window = seconds(20);
  };
  t.script.silent = true; // Solicits retransmitted after 1, 2, 4, 8 ... s
  std::uint64_t limited = 0;
  (void)t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        limited = c.stats().rate_limited;
        return t.n.w.now() >= instant{} + seconds(40);
      },
      seconds(60), [](auto&, auto&) {});
  const auto sols = t.script.of(dhcp6::message_type::solicit);
  REQUIRE(!sols.empty());
  // In any span of time T, at most 2 + T / 10 s.
  for (std::size_t i = 0; i < sols.size(); ++i)
    for (std::size_t j = i + 1; j < sols.size(); ++j)
      CHECK((j - i + 1) <=
            2 + static_cast<std::size_t>((sols[j]->at - sols[i]->at).ns / seconds(10).ns));
  CHECK(limited >= 1u);
}

TEST_CASE("dhcp6: the address is bound only when DAD has finished with it, however long that "
          "takes (RFC 8415 18.2.10.1)") {
  // Four solicitations a second apart: DAD runs 4 s, past the client's first look at 2 s.
  lab t(1, [](net::stack_config& c) { c.ipv6_dad_transmits = 4; });
  bool tentative_at_bind = true;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        if (c.current() != dhcp6::state::bound)
          return false;
        const auto* s = t.client_stack().find_ipv6_address(leased(0x50));
        tentative_at_bind = !s || s->state == net::v6::address_state::tentative;
        return true;
      },
      seconds(60), [](auto&, auto&) {}));
  CHECK(!tentative_at_bind);
  const auto& req = *t.script.of(dhcp6::message_type::request)[0];
  CHECK(t.n.w.now() - req.at >= seconds(4));
}

namespace {
// A host whose router advertised Managed, and that does nothing else.
struct managed_host {
  bool managed() { return true; }
  bool other() { return false; }
  void bind(const dhcp6::lease&) {}
  void unbind(const dhcp6::lease&) {}
  bool tentative(const io::ipv6_address&) { return false; }
  bool duplicate(const io::ipv6_address&) { return false; }
  void configure(const dhcp6::other_config&) {}
};
// A socket whose every operation fails at once.
struct broken6_socket {
  using endpoint_type = io::ipv6_endpoint;
  unsigned receives = 0, sends = 0;
  io::testing::ready<io::completion<io::datagram_info<io::ipv6_endpoint>>>
  receive_from(vtr::lease l, io::cancel_token = {}) {
    ++receives;
    return {{std::unexpected(io::error::io_failure), std::move(l)}};
  }
  io::testing::ready<io::completion<std::size_t>> send_to(vtr::lease l, io::ipv6_endpoint,
                                                          io::cancel_token = {}) {
    ++sends;
    return {{std::unexpected(io::error::io_failure), std::move(l)}};
  }
  io::ipv6_endpoint local_endpoint() const noexcept { return {}; }
};
} // namespace

TEST_CASE("dhcp6: a socket whose every operation fails is retried on the backoff, not in a "
          "spin") {
  // The client once ended its run when no timer could be armed either (a stalled flag);
  // arming cannot fail now (decision 0093), and each failure waits its retransmission.
  lab t;
  broken6_socket sock;
  managed_host host;
  dhcp6::config cfg{.seed = {0x6468, 0x6336}};
  dhcp6::client<broken6_socket, exec::executor, managed_host> c(
      sock, t.n.ex, host, t.client_stack().mac(), t.pool, cfg);
  io::cancel_source stop;
  t.n.ex.spawn(c.run(stop.token()));
  (void)t.n.run_until([&] { return t.n.ex.now() >= instant{seconds(60).ns}; });
  CHECK(sock.sends >= 2u);
  CHECK(sock.sends + sock.receives <= 40u); // SOLICIT's backoff from 1 s: a handful a minute
  CHECK_EQ(c.stats().send_errors, sock.sends);
  stop.request_cancel();
  (void)t.n.run_until([&] { return t.n.ex.stats().live_tasks == 0; }, seconds(5));
}

TEST_CASE("dhcp6: a pool of buffers too short for a message sends nothing, and says so") {
  lab t;
  fixed_buffer_pool<dhcp6::max_request_size - 1, 8> small;
  broken6_socket sock;
  managed_host host;
  dhcp6::client<broken6_socket, exec::executor, managed_host> c(
      sock, t.n.ex, host, t.client_stack().mac(), small, {.seed = {0x6468, 0x6336}});
  io::cancel_source stop;
  t.n.ex.spawn(c.run(stop.token()));
  (void)t.n.run_until([&] { return t.n.ex.now() >= instant{seconds(60).ns}; });
  CHECK_EQ(sock.sends, 0u);
  CHECK(c.stats().send_short_buffer >= 3u);
  CHECK(c.stats().send_short_buffer <= 10u);
  stop.request_cancel();
  (void)t.n.run_until([&] { return t.n.ex.stats().live_tasks == 0; }, seconds(5));
}

// --- the codec ---------------------------------------------------------------------------------
namespace {
std::vector<std::byte> server_message(std::uint8_t type, std::initializer_list<std::uint8_t> opts) {
  std::vector<std::byte> v{std::byte{type}, std::byte{1}, std::byte{2}, std::byte{3}};
  for (auto b : opts)
    v.push_back(std::byte{b});
  return v;
}
} // namespace

TEST_CASE("dhcp6: parse refuses short, cut-short, relay and client messages") {
  const auto empty = server_message(7, {});
  CHECK(!dhcp6::parse(std::span(empty).first(3), 1));
  CHECK(dhcp6::parse(empty, 1).has_value());
  CHECK(!dhcp6::parse(server_message(7, {0, 23, 0, 16, 1, 2}), 1)); // option past the end
  CHECK(!dhcp6::parse(server_message(7, {0, 23, 0}), 1));           // header cut short
  CHECK(!dhcp6::parse(server_message(13, {}), 1));                  // Relay-reply
  CHECK(!dhcp6::parse(server_message(1, {}), 1));                   // Solicit
  CHECK(!dhcp6::parse(server_message(3, {}), 1));                   // Request
  auto m = dhcp6::parse(server_message(2, {}), 1);
  REQUIRE(m.has_value());
  CHECK_EQ(m->xid, 0x010203u);
}

TEST_CASE("dhcp6: an IA_NA with T1 above T2 is discarded; an address with preferred above valid "
          "is discarded; one with valid 0 is a withdrawal") {
  // IA_NA 1, T1 20, T2 10, one address.
  auto bad_times =
      dhcp6::parse(server_message(7, {0,  3, 0, 40, 0,  0,    0, 1, 0, 0,  0, 20, 0, 0, 0,
                                      10, 0, 5, 0,  24, 0x20, 1, 0, 0, 0,  0, 0,  0, 0, 0,
                                      0,  0, 0, 0,  0,  1,    0, 0, 0, 10, 0, 0,  0, 20}),
                   1);
  REQUIRE(bad_times.has_value());
  CHECK(!bad_times->has_ia);
  CHECK(!bad_times->has_address);
  // T2 0 with T1 nonzero is allowed (the client chooses T2).
  auto t2_zero = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 1, 0, 0, 0, 20, 0, 0, 0, 0, 0, 5,  0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0,  0, 1, 0, 0, 0, 10, 0, 0,  0,    20}),
      1);
  REQUIRE(t2_zero.has_value());
  CHECK(t2_zero->has_address);
  // Preferred 30 above valid 20.
  auto bad_life = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5,  0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 30, 0, 0,  0,    20}),
      1);
  REQUIRE(bad_life.has_value());
  CHECK(bad_life->has_ia);
  CHECK(!bad_life->has_address);
  CHECK(!bad_life->address_withdrawn);
  // Valid 0.
  auto gone = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0,  0,    0}),
      1);
  REQUIRE(gone.has_value());
  CHECK(!gone->has_address);
  CHECK(gone->address_withdrawn);
  // Another IAID: not ours.
  auto other = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5,  0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 10, 0, 0,  0,    20}),
      1);
  REQUIRE(other.has_value());
  CHECK(!other->has_ia);
}

TEST_CASE("dhcp6: an address with a failure status is not taken; an IA's status is kept") {
  // IA_NA 1 holding an address with status NoAddrsAvail inside it, then the IA's own
  // status NotOnLink.
  auto m = dhcp6::parse(
      server_message(7, {0, 3,  0, 52, 0,    0, 0, 1,  0, 0,  0, 0, 0, 0, 0, 0,             //
                         0, 5,  0, 30, 0x20, 1, 0, 0,  0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, //
                         0, 0,  0, 10, 0,    0, 0, 20, 0, 13, 0, 2, 0, 2,                   //
                         0, 13, 0, 2,  0,    4}),
      1);
  REQUIRE(m.has_value());
  CHECK(m->has_ia);
  CHECK(!m->has_address);
  REQUIRE(m->ia_status.has_value());
  CHECK(*m->ia_status == dhcp6::status::not_on_link);
}

TEST_CASE("dhcp6: SOL_MAX_RT and INF_MAX_RT outside 60 to 86400 are ignored; DNS servers are "
          "read up to the limit") {
  auto m = dhcp6::parse(server_message(7, {0, 82, 0, 4, 0, 0, 0, 59,        // SOL_MAX_RT 59
                                           0, 83, 0, 4, 0, 1, 0x51, 0x81}), // INF_MAX_RT 86401
                        1);
  REQUIRE(m.has_value());
  CHECK(!m->sol_max_rt);
  CHECK(!m->inf_max_rt);
  auto n =
      dhcp6::parse(server_message(7, {0, 82, 0, 4, 0, 0, 0, 60, 0, 83, 0, 4, 0, 1, 0x51, 0x80}), 1);
  REQUIRE(n.has_value());
  CHECK_EQ(n->sol_max_rt.value_or(0), 60u);
  CHECK_EQ(n->inf_max_rt.value_or(0), 86400u);
  std::vector<std::uint8_t> dns{0, 23, 0, 64};
  for (int i = 0; i < 64; ++i)
    dns.push_back(static_cast<std::uint8_t>(i / 16 + 1));
  std::vector<std::byte> msg = server_message(7, {});
  for (auto b : dns)
    msg.push_back(std::byte{b});
  auto d = dhcp6::parse(msg, 1);
  REQUIRE(d.has_value());
  CHECK_EQ(d->dns_count, dhcp6::max_dns_servers);
  CHECK_EQ(int{d->dns[2].bytes[0]}, 3);
  // A length not a multiple of 16 is ignored.
  auto e = dhcp6::parse(server_message(7, {0, 23, 0, 3, 1, 2, 3}), 1);
  REQUIRE(e.has_value());
  CHECK_EQ(e->dns_count, 0u);
}

TEST_CASE("dhcp6: the client's coroutine frames all come from its Frames allocator") {
  frame_set frames;
  lab t;
  t.frames.set = &frames;
  REQUIRE(t.scenario(
      true, false,
      [&](client_type& c, net::dhcp6_host_adapter&) {
        return t.script.count(dhcp6::message_type::renew) >= 2 &&
               c.current() == dhcp6::state::bound;
      },
      seconds(200), [](auto&, auto&) {}));
  // The states' frames at least: an optimizing Clang puts run's in the test's coroutine,
  // which awaits it at once, but run holds its states' in one block.
  CHECK(frames.allocations > 0);
  CHECK_EQ(frames.in_use(), 0u);
}
