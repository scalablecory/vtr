// Prints the addresses of the names on its command line. It asks the servers that this machine
// uses, from /etc/resolv.conf.
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

const char* in_words(dns::status code) {
  switch (code) {
  case dns::status::no_such_name:
    return "there is no such name";
  case dns::status::no_data:
    return "it has no IPv4 address";
  case dns::status::bad_name:
    return "that is not a name";
  case dns::status::no_servers:
    return "/etc/resolv.conf has no server with an IPv4 address";
  case dns::status::timed_out:
    return "no server answered";
  default:
    return "the servers could not say";
  }
}

vtr::task<void> look_up(auto& resolver, std::span<char*> names) {
  for (const char* name : names) {
    const dns::result found = co_await resolver.resolve(name, dns::type_a);
    if (found.code != dns::status::ok)
      std::printf("%s: %s\n", name, in_words(found.code));
    for (std::size_t i = 0; i < found.count; ++i) {
      char address[16] = {};
      io::format(found.v4(i), address);
      std::printf("%s has address %s\n", name, address);
    }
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
  using udp_sockets = vtr::uring::legacy::udp_socket_source;
  udp_sockets sockets{vtr::uring::udp_socket_source{&ring}};
  vtr::paged_buffer_pool<> buffers{2048};

  dns::resolver<udp_sockets, vtr::exec::executor> resolver(sockets, loop, buffers,
                                                           {.seed = secret});
  resolver.set_servers(std::span(servers).first(count));
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1)), ring);
}
