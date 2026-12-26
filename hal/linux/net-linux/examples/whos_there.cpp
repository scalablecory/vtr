// Which of these computers have a web server? whos_there HOST...
#include "knock.hpp"

#include <cstdio>
#include <vtr/net/system_network.hpp>

// guide: tell
task<void> tell(auto& net, std::span<const std::string_view> hosts) {
  auto names = net.resolver(); // as this system finds them
  const auto found = co_await knock_everywhere(net, names, hosts, 80);
  for (std::size_t i = 0; i < hosts.size(); ++i)
    std::printf("%s: %s\n", hosts[i].data(), found[i].c_str());
}

int main(int argc, char** argv) try {
  const std::vector<std::string_view> hosts(argv + 1, argv + argc);
  net::run([&](auto& net) { return tell(net, hosts); });
} catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
// guide: end
