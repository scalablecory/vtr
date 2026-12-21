// hello-web's twin found by name: hello.cpp (web::mdns("vtr"), with web::https) on the
// simulated web host, and a client on the segment that resolves vtr.local by a legacy
// unicast query to port 5353 (RFC 6762 6.7), browses the DNS-SD services (RFC 6763 4 and
// 12.1), and then GETs the greeting. Host 2 serves the application, 4 is the client; the
// link faults in their own case.
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/test_services.hpp>

#include "ipv6_link.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;

// Resolves `name`'s A record through the responder on host 2, port 5353.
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

// A DNS-SD service instance as a browse answers it: the instance's name from the PTR
// record and the port from the SRV record of the same name.
struct instance {
  std::string name;
  std::uint16_t port = 0;
};

// The name in `n` as dotted text ("vtr._https._tcp.local").
std::string dotted(const dns::name& n) {
  std::string out;
  for (std::size_t i = 0; i < n.size && n.bytes[i] != 0; i += 1 + n.bytes[i]) {
    if (!out.empty())
      out += '.';
    out.append(reinterpret_cast<const char*>(n.bytes + i + 1), n.bytes[i]);
  }
  return out;
}

// Browses `service` ("_https._tcp.local") with one legacy unicast PTR query to the
// responder at `responder`: the instances its answer names, each with the port of the SRV
// record the answer carries for it (RFC 6763 12.1: SRV in the additional section).
task<void> browse(net::stack& client, buffer_pool& pool, io::ipv4_address responder,
                  const char* service, std::vector<instance>* out) {
  net::udp_socket socket = client.udp_bind(0);
  vtr::lease query = pool.try_acquire();
  dns::writer w(query.spare());
  dns::name qname;
  if (!qname.assign(service))
    co_return;
  w.write_header({.id = 0x5d5d, .qdcount = 1});
  w.write_question(qname, dns::type_ptr, dns::class_in);
  if (!w.ok())
    co_return;
  query.commit(static_cast<std::uint32_t>(w.size()));
  if (!(co_await socket.send_to(std::move(query), {responder, vtr::mdns::port}, {})).status)
    co_return;
  auto c = co_await socket.receive_from(pool.try_acquire(), {});
  if (!c.status)
    co_return;
  dns::reader r(c.buffer.bytes());
  const auto h = r.read_header();
  if (!h || !h->is_response() || h->id != 0x5d5d)
    co_return;
  dns::reader::question q;
  for (std::uint16_t i = 0; i < h->qdcount; ++i)
    if (!r.read_question(q))
      co_return;
  std::vector<std::pair<std::string, std::uint16_t>> ports;
  const unsigned records = h->ancount + h->nscount + h->arcount;
  for (unsigned i = 0; i < records; ++i) {
    dns::reader::record rec;
    if (!r.read_record(rec))
      co_return;
    if (rec.type == dns::type_ptr && dotted(rec.rname) == service) {
      const std::size_t next = r.offset();
      r.seek(static_cast<std::size_t>(rec.rdata.data() - c.buffer.bytes().data()));
      dns::name target;
      if (!r.read_name(target))
        co_return;
      r.seek(next);
      out->push_back({dotted(target), 0});
    } else if (rec.type == dns::type_srv && rec.rdata.size() >= 6) {
      ports.emplace_back(dotted(rec.rname), load_be16(rec.rdata.data() + 4));
    }
  }
  for (instance& found : *out)
    for (const auto& [name, port] : ports)
      if (name == found.name)
        found.port = port;
}

struct twin {
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {})
      : env(random::key{seed, 2}), sim(seed, link) {
    sim.add_host(1);
    sim.add_host(2);
    sim.add_host(3);
    sim.add_host(4);
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
    sockets.emplace(net::udp_socket_source{&sim.hosts[3]->net});
    // Four rounds: on the lossy link (5% each way, ARP included) two rounds fail about one
    // seed in a hundred, so the check would depend on how the other traffic falls.
    resolver.emplace(*sockets, sim.ex, resolver_pool,
                     dns::config{.seed = random::key{seed, 9}, .attempts = 4});
    const io::ipv4_endpoint responder{addr(2), vtr::mdns::port};
    resolver->set_servers(std::span(&responder, 1));
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  dns::result resolve(const char* name) {
    dns::result out;
    REQUIRE(sim.run(lookup(*resolver, name, &out), seconds(60)));
    return out;
  }
  std::vector<instance> browse_service(const char* service) {
    std::vector<instance> out;
    REQUIRE(sim.run(browse(sim.hosts[3]->net, client_pool, addr(2), service, &out), seconds(10)));
    return out;
  }

  // The pools and the environment (which owns the application's) before the network.
  fixed_buffer_pool<2048, 8> resolver_pool;
  fixed_buffer_pool<4096, 8> client_pool;
  web::sim_host::environment env;
  hello_twin::twin_network sim; // IPv6 on every host (hello.cpp passes web::ipv6), no router
  std::optional<net::legacy::udp_socket_source> sockets;
  std::optional<resolver_type> resolver;
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web mdns twin: vtr.local resolves to the host once it is announced") {
  twin t;
  REQUIRE(t.started == 0);
  REQUIRE(t.env.mdns != nullptr);
  // Probing (three probes 250 ms apart after up to 250 ms) and the first announcement.
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 1; }, seconds(10)));
  CHECK(t.env.mdns->probes >= 3u);
  const dns::result found = t.resolve("vtr.local");
  CHECK(found.code == dns::status::ok);
  REQUIRE(found.count == 1);
  CHECK(found.v4(0) == addr(2));
  CHECK_EQ(t.env.mdns->legacy_unicast, 1u);
  int code = 0;
  REQUIRE(t.sim.run(get_root(t.sim.hosts[3]->net, t.client_pool, found.v4(0), &code), seconds(30)));
  CHECK_EQ(code, 200);
}

TEST_CASE("hello-web mdns twin: another name is not answered") {
  twin t;
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 1; }, seconds(10)));
  const dns::result other = t.resolve("other.local");
  CHECK(other.code != dns::status::ok);
  CHECK_EQ(other.count, 0u);
}

TEST_CASE("hello-web mdns twin: DNS-SD advertises vtr as _http._tcp on 80 and _https._tcp on "
          "443") {
  twin t;
  REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 1; }, seconds(10)));
  const auto http = t.browse_service("_http._tcp.local");
  REQUIRE(http.size() == 1);
  CHECK_EQ(http[0].name, std::string("vtr._http._tcp.local"));
  CHECK_EQ(http[0].port, 80u);
  const auto https = t.browse_service("_https._tcp.local");
  REQUIRE(https.size() == 1);
  CHECK_EQ(https[0].name, std::string("vtr._https._tcp.local"));
  CHECK_EQ(https[0].port, 443u);
}

TEST_CASE("hello-web mdns twin: on a lossy, duplicating link the name still resolves") {
  const sim::link_config faults{
      .latency = microseconds(200), .jitter = microseconds(400), .loss = 0.05, .duplicate = 0.02};
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    twin t(seed, faults);
    REQUIRE(t.sim.run_until([&] { return t.env.mdns->announcements >= 1; }, seconds(10)));
    const dns::result found = t.resolve("vtr.local");
    CHECK(found.code == dns::status::ok);
    CHECK(found.count == 1 && found.v4(0) == addr(2));
  }
}

// The UEFI host sizes its stack this way (uefi_services.hpp): its defaults plus each
// option's sockets, so an option's socket always binds.
TEST_CASE("hello-web mdns twin: a native host's stack limits add each option's needs") {
  const net::stack_limits base{}; // at run time, as a stack's limits are
  constexpr auto needs = web_host::needs_of<web::mdns, web::test_services>;
  const net::stack_limits sized = web_host::with_needs(base, needs);
  CHECK_EQ(needs.udp_sockets, 1u);
  CHECK_EQ(needs.listeners, 2u);
  CHECK_EQ(needs.connections, 2 * web_host::bulk_sessions + 2);
  CHECK_EQ(sized.connections, base.connections + needs.connections);
  CHECK_EQ(sized.listeners, base.listeners + needs.listeners);
  CHECK_EQ(sized.udp_sockets, base.udp_sockets + needs.udp_sockets);
  CHECK_EQ(sized.arp_pending, base.arp_pending);
}
