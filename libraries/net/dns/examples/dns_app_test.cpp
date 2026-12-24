// A test of a function that looks a name up: it meets a name server that answers, one that
// does not know the name and one that says nothing, on a network inside the program.
#include "test_network.hpp"

#include <cstdio>
#include <optional>
#include <vtr/dns/testing/server.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
using dns::testing::server_script;

namespace {

// guide: code
// The code under test: where the printer is, or nothing when that is not known in 3 seconds.
vtr::task<std::optional<io::ipv4_address>> find_printer(auto& resolver, auto& loop) {
  using deadline = typename std::remove_reference_t<decltype(loop)>::deadline;
  io::cancel_source stop;
  deadline limit(loop, stop, loop.now() + vtr::time::seconds(3));
  const dns::result found =
      co_await resolver.resolve("printer.office.example", dns::type_a, stop.token());
  if (found.code != dns::status::ok)
    co_return std::nullopt;
  co_return found.v4(0);
}
// guide: end

// guide: test
// A name server on a host of the network, which follows its script until it is stopped.
vtr::task<void> name_server(vtr::net::stack& host, server_script& script, io::cancel_token stop) {
  vtr::paged_buffer_pool<> buffers{2048};
  auto socket = host.udp_bind(dns::server_port);
  co_await dns::testing::serve(socket, buffers, script, stop);
}

vtr::task<void> check(const char* what, test_network& office) {
  const double start = office.seconds();
  const auto printer = co_await find_printer(office.resolver, office.loop);
  char address[16] = "nowhere";
  if (printer)
    io::format(*printer, address);
  std::printf("%-17s %-10s after %.0f s\n", what, address, office.seconds() - start);
}

bool run(const char* what, server_script script) {
  test_network office;
  office.loop.spawn(name_server(*office.servers[0], script, office.stop.token()));
  return office.net.run(check(what, office));
}
// guide: end

} // namespace

int main() {
  // guide: cases
  server_script script;
  script.hosts[0] = {"printer.office.example", io::ipv4_address::from_octets(10, 0, 0, 77)};
  bool ran = run("it answers:", script);

  script.hosts[0].name = "scanner.office.example";
  ran &= run("another name:", script);

  script.mode = server_script::reply::silent;
  ran &= run("it says nothing:", script);
  // guide: end
  return ran ? 0 : 1;
}
