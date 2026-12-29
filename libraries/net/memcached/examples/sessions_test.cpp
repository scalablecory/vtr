// The test of sessions.hpp: a session on a good day and on bad ones, with a server that the test
// makes up. Nothing leaves the program.
#include "sessions.hpp"

#include <vtr/memcached/testing/beside.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>

// guide: cases
task<void> days(auto& net, memcached::cache& sessions, auto& server) {
  co_await sign_in(net, sessions, "Mia");
  const std::string id = server.entries.begin()->first.substr(std::string_view("session:").size());

  // It ends by itself.
  (void)co_await net.loop().sleep_for(4_min);
  co_await say_who(sessions, id);
  (void)co_await net.loop().sleep_for(2_min);
  co_await say_who(sessions, id);

  // The server has no memory left, and then says nothing any more.
  server.full = true;
  co_await sign_in(net, sessions, "Noor");
  server.full = false;
  co_await sign_in(net, sessions, "Noor");
  server.silent = true;
  co_await sign_out(sessions, server.entries.begin()->first.substr(8));
}

int main() {
  net::testing::made_up_network net; // whose hours take no time
  net::run(net, memcached::testing::beside([](auto& on, auto& sessions, auto& server) {
             return days(on, sessions, server);
           }));
}
// guide: end
