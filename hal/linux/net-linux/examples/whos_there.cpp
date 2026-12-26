// Which of these computers have a web server? whos_there HOST...
#include "knock.hpp"

#include <cstdio>
#include <vtr/net/system_network.hpp>

// guide: tell
int main(int argc, char** argv) try {
  const std::vector<std::string_view> hosts(argv + 1, argv + argc);
  net::run([&](auto& net) { return tell(net, hosts); });
} catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
// guide: end
