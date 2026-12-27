// Prints the addresses of the names on its command line. It asks the servers that this machine
// uses, from /etc/resolv.conf.
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vtr/core/output.hpp>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

vtr::task<void> look_up(auto& resolver, std::span<char*> names) {
  for (const char* name : names) {
    const dns::result found = co_await resolver.resolve(name, dns::family::ipv4);
    if (found.code != dns::status::ok)
      std::printf("%s: %s\n", name, describe(found.code));
    for (std::size_t i = 0; i < found.count; ++i)
      std::printf("%s has address %s\n", name, io::text(found.v4(i)).c_str());
  }
}

int main(int argc, char** argv) {
  // The servers to ask.
  std::ifstream file("/etc/resolv.conf");
  const std::string text(std::istreambuf_iterator<char>(file), {});
  std::array<io::ipv4_address, 3> addresses;
  std::array<io::ipv4_endpoint, 3> servers;
  const std::size_t count = dns::parse_resolv_conf(text, addresses);
  for (std::size_t i = 0; i < count; ++i)
    servers[i] = {addresses[i], dns::server_port};

  // What the resolver runs on: an event loop, sockets, memory, and a secret.
  vtr::uring::ring ring;
  vtr::random::getrandom_source entropy;
  vtr::random::key secret{0, 0};
  if (!ring.init() || !vtr::random::make_key(entropy, secret)) {
    std::puts("no io_uring, or no random numbers");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::uring::legacy::udp_socket_source sockets{vtr::uring::udp_socket_source{&ring}};
  vtr::paged_buffer_pool<> buffers{2048};

  dns::resolver resolver(sockets, loop, buffers, {.seed = secret});
  resolver.set_servers(std::span(servers).first(count));
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1)), ring);
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
}
