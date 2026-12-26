// What a network and what comes from it take of the program's memory.
#include <cstdio>
#include <vtr/allocators/pool.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

task<void> measure(net::system_network& net) {
  // guide: cost
  auto door = net.listen({io::ipv6_address::loopback(), 0});
  auto names = net.resolver();
  const auto before = alloc::default_pool::stats().allocations;
  auto caller = co_await net.connect(door.local_endpoint());
  auto visitor = co_await door.accept();
  std::printf("the network:  %5zu bytes\n", sizeof(net));
  std::printf("a listener:   %5zu bytes\n", sizeof(door));
  std::printf("a resolver:   %5zu bytes\n", sizeof(names));
  std::printf("a connection: %5zu bytes\n", sizeof(*visitor));
  // guide: end
  if (!caller || alloc::default_pool::stats().allocations - before > 2)
    std::puts("and more of the pool than the frame of connect");
}

int main() try { net::run(measure); } catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
