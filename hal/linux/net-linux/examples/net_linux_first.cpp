// A door bell: whoever connects rings it, and hears that somebody comes. Three rings, and it
// goes to sleep. Try it with `nc localhost 7000` or a browser.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

task<void> answer_the_door(net::system_network& net) {
  auto door = net.listen({io::ipv6_address::any(), 7000}); // IPv4 and IPv6
  std::puts("the bell is on port 7000");
  for (int rings = 0; rings < 3; ++rings) {
    auto visitor = co_await door.accept();
    if (!visitor)
      continue; // it has hung up already
    std::printf("ding! %s\n", io::text(visitor->peer_endpoint().address()).c_str());
    std::array<std::byte, 32> room;
    auto words = lease::borrow(room);
    constexpr std::string_view coming = "somebody comes\n";
    std::ranges::copy(std::as_bytes(std::span(coming)), words.append(coming.size()).begin());
    (void)co_await visitor->write(std::move(words));
  }
}

int main() try {
  net::run(answer_the_door);
} catch (const failure& e) { // the port is taken, or this system gives no sockets
  return std::puts(e.what()), 1;
}
