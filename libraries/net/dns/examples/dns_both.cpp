// Asks for a name's IPv4 and IPv6 addresses at the same time, with one time limit for both. It
// runs on a network inside the program, with a name server that answers and one that does not.
#include "test_network.hpp"

#include <cstdio>
#include <string>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/testing/server.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

namespace {

// guide: both
vtr::task<void> ask(auto& resolver, std::string name, std::uint16_t type, io::cancel_token stop,
                    dns::result& found) {
  found = co_await resolver.resolve(name.c_str(), type, stop);
}

vtr::task<void> show_addresses(auto& resolver, vtr::exec::executor& loop, std::string name) {
  io::cancel_source stop;
  vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(4));
  dns::result four, six;
  co_await vtr::when_all(ask(resolver, name, dns::type_a, stop.token(), four),
                         ask(resolver, name, dns::type_aaaa, stop.token(), six));

  char address[48] = {};
  for (std::size_t i = 0; i < four.count; ++i)
    std::printf("  %.*s\n", static_cast<int>(io::format(four.v4(i), address)), address);
  for (std::size_t i = 0; i < six.count; ++i)
    std::printf("  %.*s\n", static_cast<int>(io::format(six.v6(i), address)), address);
  if (four.count + six.count == 0)
    std::printf("  no address\n");
}
// guide: end

vtr::task<void> name_server(vtr::net::stack& host, dns::testing::server_script& script,
                            io::cancel_token stop) {
  vtr::paged_buffer_pool<> buffers{2048};
  auto socket = host.udp_bind(dns::server_port);
  co_await dns::testing::serve(socket, buffers, script, stop);
}

bool run(const char* what, dns::testing::server_script script) {
  test_network t;
  t.loop.spawn(name_server(*t.servers[0], script, t.stop.token()));
  std::printf("%s\n", what);
  const double start = t.seconds();
  const bool ran = t.net.run(show_addresses(t.resolver, t.loop, "www.example.com"));
  std::printf("  after %.0f s\n", t.seconds() - start);
  return ran;
}

} // namespace

int main() {
  dns::testing::server_script script;
  io::ipv6_address six{};
  six.bytes = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
  script.hosts[0] = {"www.example.com", io::ipv4_address::from_octets(192, 0, 2, 10), 300, six};
  bool ran = run("a server that answers:", script);
  script.mode = dns::testing::server_script::reply::silent;
  ran &= run("one that does not:", script);
  return ran ? 0 : 1;
}
