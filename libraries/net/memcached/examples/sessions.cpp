// Signs somebody in, says who has a session, and signs them out.
#include "sessions.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

task<bool> serve(auto& net, std::string_view server, std::string_view what, std::string_view word) {
  // A person waits here, and has no session without the server: so it gets a second.
  memcached::cache sessions(net, {.address = server, .within = 1_s});
  if (what == "in")
    co_return co_await sign_in(net, sessions, word);
  if (what == "out")
    co_return co_await sign_out(sessions, word);
  co_return co_await say_who(sessions, word);
}

int main(int argc, char** argv) try {
  const std::string_view what = argc == 4 ? argv[2] : "";
  if (what != "in" && what != "who" && what != "out")
    return std::puts("usage: sessions SERVER in NAME | who SESSION | out SESSION"), 1;
  const bool good = net::run([&](auto& net) { return serve(net, argv[1], what, argv[3]); });
  return end_of_output(good ? 0 : 1);
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
