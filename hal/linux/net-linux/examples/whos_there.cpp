// Which of these computers have a web server? whos_there HOST...
#include "knock.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

// guide: tell
int main(int argc, char** argv) try {
  const std::vector<std::string_view> hosts(argv + 1, argv + argc);
  net::run([&](auto& net) { return tell(net, hosts); });
  return end_of_output();    // 1 when a full disk did not take all of it
} catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
// guide: end
