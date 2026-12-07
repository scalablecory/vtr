// DHCP client against a scripted server, both on the native stack over a simulated
// segment.
#include "sim_network.hpp"

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
struct server_script {
  unsigned ignore_discovers = 0; // silence for the first N discovers
  unsigned nak_requests = 0;     // NAK the first N requests
  bool stop_after_bind = false;  // go silent once a lease was acknowledged
  std::uint32_t lease_seconds = 120;
  std::uint8_t next_host = 50;
  unsigned discovers = 0, requests = 0, declines = 0, renewals = 0;
  bool bound = false;
};

std::size_t reply(std::span<std::byte> out, const dhcp::message& req, dhcp::message_type type,
                  io::ipv4_address yi, std::uint32_t lease) {
  std::memset(out.data(), 0, 300);
  out[0] = std::byte{2};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, req.xid);
  store_be16(out.data() + 10, req.flags);
  store_be32(out.data() + 16, yi.value);
  std::memcpy(out.data() + 28, req.chaddr.bytes.data(), 6);
  store_be32(out.data() + 236, dhcp::magic_cookie);
  std::size_t i = 240;
  auto opt = [&](std::uint8_t code, std::uint32_t v, std::size_t len) {
    out[i++] = std::byte{code};
    out[i++] = std::byte(static_cast<std::uint8_t>(len));
    if (len == 1)
      out[i] = std::byte(static_cast<std::uint8_t>(v));
    else
      store_be32(out.data() + i, v);
    i += len;
  };
  opt(53, static_cast<std::uint32_t>(type), 1);
  opt(54, addr(1).value, 4);
  if (type != dhcp::message_type::nak) {
    opt(51, lease, 4);
    opt(1, 0xffffff00u, 4);
    opt(3, addr(1).value, 4);
  }
  out[i++] = std::byte{255};
  return 300;
}

task<void> server(net::stack& st, server_script& sc, io::cancel_token stop) {
  auto sock = st.udp_bind(dhcp::server_port);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 8> pool;
  io::ipv4_address offered{};
  while (!stop.requested()) {
    auto c = co_await sock->receive_from(pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    auto m = dhcp::parse(c.buffer.bytes());
    if (!m || m->op != 1 || !m->type)
      continue;
    if (sc.stop_after_bind && sc.bound)
      continue;
    lease out = pool.try_acquire();
    std::size_t n = 0;
    io::ipv4_endpoint to{io::ipv4_address::broadcast(), dhcp::client_port};
    switch (*m->type) {
    case dhcp::message_type::discover:
      if (++sc.discovers <= sc.ignore_discovers)
        continue;
      offered = addr(sc.next_host);
      n = reply(out.spare(), *m, dhcp::message_type::offer, offered, sc.lease_seconds);
      break;
    case dhcp::message_type::request:
      ++sc.requests;
      if (!m->ciaddr.is_any()) {
        ++sc.renewals;
        to = {m->ciaddr, dhcp::client_port};
        n = reply(out.spare(), *m, dhcp::message_type::ack, m->ciaddr, sc.lease_seconds);
        break;
      }
      if (sc.nak_requests > 0) {
        --sc.nak_requests;
        n = reply(out.spare(), *m, dhcp::message_type::nak, {}, 0);
        break;
      }
      n = reply(out.spare(), *m, dhcp::message_type::ack, m->requested.value_or(offered),
                sc.lease_seconds);
      sc.bound = true;
      break;
    case dhcp::message_type::decline:
      ++sc.declines;
      ++sc.next_host;
      continue;
    default:
      continue;
    }
    out.commit(static_cast<std::uint32_t>(n));
    (void)co_await sock->send_to(std::move(out), to);
  }
}

struct setup {
  explicit setup(std::uint64_t seed = 1) : n(seed) {
    n.add_host(1);        // server, 10.0.0.1
    n.add_host(2, false); // client, unconfigured
  }
  sim_network n;
  server_script script;
  io::cancel_source stop;
  fixed_buffer_pool<2048, 8> pool;
  ip::interface_config seen{}; // the interface when the scenario's condition held
  instant done_at{};

  using client_type = dhcp::client<net::udp_socket, exec::executor, net::dhcp_host_adapter>;

  task<void> run_client(client_type& c) { co_await c.run(stop.token()); }
};
} // namespace

namespace {
task<void> scenario(setup& s, std::function<bool(setup&, setup::client_type&)> until,
                    duration limit, bool* ok) {
  auto& client_stack = s.n.hosts[1]->net;
  auto sock = client_stack.udp_bind(dhcp::client_port);
  VTR_ASSERT(sock.has_value());
  net::dhcp_host_adapter host(client_stack);
  dhcp::config cfg{.seed = random::key{0x6468, 0x6370}};
  cfg.hostname = "vtr";
  setup::client_type c(*sock, s.n.ex, host, client_stack.mac(), s.pool, cfg);
  s.n.ex.spawn(server(s.n.hosts[0]->net, s.script, s.stop.token()));
  s.n.ex.spawn(s.run_client(c));
  const instant end = s.n.ex.now() + limit;
  while (s.n.ex.now() < end && !until(s, c))
    co_await s.n.ex.sleep_for(milliseconds(100));
  *ok = until(s, c);
  s.seen = client_stack.interface();
  s.done_at = s.n.ex.now();
  s.stop.request_cancel();
  co_await s.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("dhcp: binds, configures the stack and renews at T1") {
  setup s;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s,
      [](setup& st, setup::client_type& c) {
        return c.current() == dhcp::state::bound && st.script.renewals >= 2;
      },
      seconds(400), &ok)));
  CHECK(ok);
  auto& ifc = s.seen;
  CHECK(ifc.address == addr(50));
  CHECK_EQ(ifc.prefix_length, 24);
  CHECK(ifc.gateway == addr(1));
}

TEST_CASE("dhcp: retries with backoff through server silence, and survives a NAK") {
  setup s;
  s.script.ignore_discovers = 3;
  s.script.nak_requests = 1;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(300), &ok)));
  CHECK(ok);
  CHECK(s.script.discovers >= 5u); // 3 ignored, 1 answered then NAKed, 1 more
  CHECK(s.done_at >
        instant{seconds(4 + 8 + 16 - 3).ns}); // exponential backoff (with +/-1 s jitter)
}

TEST_CASE("dhcp: declines a conflicting address and takes the next offer") {
  setup s;
  s.n.add_host(50); // already using 10.0.0.50
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(120), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.declines, 1u);
  CHECK(s.seen.address == addr(51));
}

TEST_CASE("dhcp: lease expiry after server loss unconfigures the interface") {
  setup s;
  s.script.stop_after_bind = true;
  bool ok = false;
  bool was_bound = false;
  REQUIRE(s.n.run(scenario(
      s,
      [&was_bound](setup& st, setup::client_type& c) {
        was_bound |= c.current() == dhcp::state::bound;
        return was_bound && c.stats().expirations == 1 &&
               !st.n.hosts[1]->net.interface().configured();
      },
      seconds(400), &ok)));
  CHECK(ok);
}

// The generator seed has no default: forgetting it does not compile.
static_assert(!std::is_default_constructible_v<vtr::dhcp::config>);
