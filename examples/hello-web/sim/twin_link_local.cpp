// hello-web's twin with no DHCP server: hello.cpp (web::link_local, web::mdns("vtr")) on a
// simulated host with no IPv4 address. Once the option's wait has passed the host claims a
// 169.254/16 address (RFC 3927), serves on it and answers vtr.local with it; a lease then
// replaces it, and giving the lease up brings a link-local address back. Host 2 serves the
// application; host 3 is a client on the leased subnet, host 4 one with a link-local address
// of its own (169.254.200.4/16).
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/linklocal/engine.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web/link_local.hpp>

#include "ipv6_link.hpp"
#include "logged.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;
using phase = web_host::native_link_local::phase;

constexpr io::ipv4_address client_link_local{0xa9fec804}; // 169.254.200.4

// Resolves `name`'s A record.
task<void> lookup(resolver_type& resolver, const char* name, dns::result* out) {
  *out = co_await resolver.resolve(name, 1);
}

// GET / from the application by `address`: the status code, 0 when nothing answered.
task<void> get_root(net::stack& client, buffer_pool& pool, io::ipv4_address address, int* code) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({address, 80}, {});
  if (!s)
    co_return;
  const std::string_view request = "GET / HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  vtr::lease in = pool.try_acquire();
  for (;;) {
    auto c = co_await s->read(std::move(in), {});
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      break;
    text.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
    in.clear();
  }
  if (text.starts_with("HTTP/1.1 "))
    *code = std::stoi(text.substr(9, 3));
}

// The event log's link-local line for `address`: "LEVEL net link-local address A WHAT".
std::string log_line(char level, io::ipv4_address address, std::string_view what) {
  char text[16];
  text[io::format(address, text)] = 0;
  return std::string(1, level) + " net link-local address " + text + " " + std::string(what);
}

// The application on host 2, started with no IPv4 address, and its two clients.
struct twin {
  explicit twin(std::uint64_t seed = 1) : env(random::key{seed, 2}), sim(seed) {
    sim.add_host(1);
    sim.add_host(2, false);
    sim.add_host(3);
    sim.add_host(4, ip::interface_config{client_link_local, 16, {}});
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  // vtr.local's A record, asked of the responder at `responder` from host `client` (3 or 4)
  // by a legacy unicast query.
  dns::result resolve(std::size_t client, io::ipv4_address responder) {
    net::legacy::udp_socket_source sockets(net::udp_socket_source{&sim.hosts[client - 1]->net});
    resolver_type resolver(sockets, sim.ex, resolver_pool,
                           dns::config{.seed = random::key{client, 9}, .attempts = 4});
    const io::ipv4_endpoint server{responder, vtr::mdns::port};
    resolver.set_servers(std::span(&server, 1));
    dns::result out;
    REQUIRE(sim.run(lookup(resolver, "vtr.local", &out), seconds(60)));
    return out;
  }
  // GET / from host `client` (3 or 4) to `address`: the status, 0 when nothing answered.
  int get(std::size_t client, io::ipv4_address address) {
    int code = 0;
    REQUIRE(
        sim.run(get_root(sim.hosts[client - 1]->net, client_pool, address, &code), seconds(30)));
    return code;
  }
  [[nodiscard]] io::ipv4_address held() const { return sim.hosts[1]->net.interface().address; }
  // The simulated lease on host 2, as the UEFI host's DHCP client applies one.
  void lease() {
    sim.hosts[1]->net.configure({addr(2), 24, {}});
    env.address_changed();
  }
  void give_up() {
    sim.hosts[1]->net.configure({});
    env.address_changed();
  }
  // Runs until host 2 holds a link-local address the part has bound.
  bool claimed(duration within) {
    return sim.run_until(
        [&] { return linklocal::is_link_local(held()) && env.link_local->address() == held(); },
        within);
  }
  // The event log's lines (the drain given a millisecond to run) that start with `prefix`.
  std::vector<std::string> logged(std::string_view prefix) {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    std::vector<std::string> out;
    for (std::string& line : hello_twin::logged_lines(env.log))
      if (line.starts_with(prefix))
        out.push_back(std::move(line));
    return out;
  }

  fixed_buffer_pool<2048, 8> resolver_pool;
  fixed_buffer_pool<4096, 8> client_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim;
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web link-local twin: no lease, a 169.254/16 address, served and named") {
  twin t;
  REQUIRE(t.started == 0);
  REQUIRE(t.env.link_local != nullptr);
  // The option's wait (ten seconds by default) passes with no address and no claim.
  REQUIRE(t.sim.run_until([] { return false; }, seconds(9)) == false);
  CHECK(t.held().is_any());
  CHECK_EQ(t.env.link_local->engine().stats().probes, 0u);
  CHECK(t.env.link_local->current() == phase::fallback);
  const std::uint64_t announced = t.env.mdns->announcements; // over IPv6 so far, if any
  // Then PROBE_WAIT, three probes and ANNOUNCE_WAIT: well within twenty seconds.
  REQUIRE(t.claimed(seconds(20)));
  CHECK(t.env.link_local->current() == phase::claiming);
  CHECK_EQ(t.env.link_local->stats().fallbacks, 1u);
  const io::ipv4_address address = t.held();
  CHECK_EQ(t.sim.hosts[1]->net.interface().prefix_length, 0);
  // The event log says so, once.
  const auto bound = t.logged("I net link-local address ");
  REQUIRE(bound.size() == 1u);
  CHECK_EQ(bound[0], log_line('I', address, "bound"));
  // The responder heard of the address and announces it; vtr.local answers with it, and
  // the greeting is served there, to a client on the link-local subnet.
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements > announced; }, seconds(10)));
  const dns::result found = t.resolve(4, address);
  CHECK(found.code == dns::status::ok);
  REQUIRE(found.count == 1);
  CHECK(found.v4(0) == address);
  CHECK_EQ(t.get(4, address), 200);
}

TEST_CASE("hello-web link-local twin: a lease replaces the address, and its loss restores one") {
  twin t;
  REQUIRE(t.claimed(seconds(30)));
  const io::ipv4_address link_local = t.held();
  const std::uint64_t announced = t.env.mdns->announcements;
  t.lease();
  REQUIRE(
      t.sim.run_until([&] { return t.env.link_local->current() == phase::leased; }, seconds(5)));
  CHECK(t.held() == addr(2));
  CHECK(t.env.link_local->address().is_any());
  CHECK_EQ(t.env.link_local->stats().leases, 1u);
  CHECK_EQ(t.sim.hosts[1]->net.interface().prefix_length, 24); // the lease's, not prefix 0
  // vtr.local now names the lease's address, to a client on the leased subnet.
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements > announced; }, seconds(10)));
  const dns::result found = t.resolve(3, addr(2));
  REQUIRE(found.count == 1);
  CHECK(found.v4(0) == addr(2));
  CHECK_EQ(t.get(3, addr(2)), 200);
  CHECK(t.held() != link_local);
  // A lease held, no claim however long: the agent stays stopped.
  REQUIRE(t.sim.run_until([] { return false; }, seconds(30)) == false);
  CHECK(t.held() == addr(2));
  // The lease given up: the wait again, then a link-local address.
  t.give_up();
  REQUIRE(
      t.sim.run_until([&] { return t.env.link_local->current() == phase::fallback; }, seconds(1)));
  REQUIRE(t.sim.run_until([] { return false; }, seconds(9)) == false);
  CHECK(t.held().is_any());
  REQUIRE(t.claimed(seconds(20)));
  CHECK_EQ(t.env.link_local->stats().fallbacks, 2u);
}

TEST_CASE("hello-web link-local twin: the event log has the address bound, given up, bound") {
  twin t;
  REQUIRE(t.claimed(seconds(30)));
  const io::ipv4_address first = t.held();
  t.lease();
  REQUIRE(
      t.sim.run_until([&] { return t.env.link_local->current() == phase::leased; }, seconds(5)));
  // The address bound, then given up for the lease (once: the lease's hook and the agent's
  // stop are one change), and no warning.
  const auto changes = t.logged("I net link-local address ");
  REQUIRE(changes.size() == 2u);
  CHECK_EQ(changes[0], log_line('I', first, "bound"));
  CHECK_EQ(changes[1], log_line('I', first, "given up for a lease"));
  CHECK(t.logged("W net link-local").empty());
  // The lease given up: a link-local address bound again, its own line.
  t.give_up();
  REQUIRE(t.claimed(seconds(30)));
  const auto again = t.logged("I net link-local address ");
  REQUIRE(again.size() == 3u);
  CHECK_EQ(again[2], log_line('I', t.held(), "bound"));
}

TEST_CASE("hello-web link-local twin: an address another host takes is replaced and named") {
  twin t;
  REQUIRE(t.claimed(seconds(30)));
  const io::ipv4_address first = t.held();
  const std::uint64_t announced = t.env.mdns->announcements;
  // Host 4 takes the same address (its gratuitous ARP; the stack defends once, then loses
  // it): the part passes the loss to the agent, which claims another (RFC 3927 2.5).
  t.sim.hosts[3]->net.configure({first, 16, {}});
  REQUIRE(t.sim.run_until([&] { return linklocal::is_link_local(t.held()) && t.held() != first; },
                          seconds(30)));
  CHECK(t.env.link_local->current() == phase::claiming);
  CHECK(t.env.link_local->address() == t.held());
  // The log: the first address lost (a warning), the second bound.
  const auto lost = t.logged("W net link-local address ");
  REQUIRE(lost.size() == 1u);
  CHECK_EQ(lost[0], log_line('W', first, "lost to a conflict"));
  const auto bound = t.logged("I net link-local address ");
  REQUIRE(bound.size() == 2u);
  CHECK_EQ(bound[1], log_line('I', t.held(), "bound"));
  // The responder heard of each change and announces the new address.
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements > announced; }, seconds(10)));
}

TEST_CASE("hello-web link-local twin: a lease before the wait ends means no claim") {
  twin t;
  REQUIRE(t.sim.run_until([] { return false; }, seconds(5)) == false);
  t.lease();
  REQUIRE(t.sim.run_until([] { return false; }, seconds(30)) == false);
  CHECK(t.held() == addr(2));
  CHECK_EQ(t.env.link_local->stats().fallbacks, 0u);
  CHECK_EQ(t.env.link_local->engine().stats().probes, 0u);
  CHECK(t.env.link_local->current() == phase::leased);
  CHECK(t.logged("I net link-local").empty()); // no address held, none given up
}
