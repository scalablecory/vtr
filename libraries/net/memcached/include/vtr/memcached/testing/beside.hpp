// The test of a program that uses memcached::cache, with a server that the test makes up:
//
//   task<void> forgets(auto& net, memcached::cache& prices, auto& server) {
//     co_await remember(prices, "lamp", 35);
//     server.silent = true; // or full, or another trouble of cache_server.hpp
//     ...
//   }
//   net::testing::made_up_network net;
//   net::run(net, memcached::testing::beside(
//       [](auto& net, auto& prices, auto& server) { return forgets(net, prices, server); }));
//
// The server is there while the program runs, on a port of the network's own machine, and ends its
// connections behind it. A program that makes its cache itself gives it `server.address()`.
// Hosted only.
#pragma once

#include <string>
#include <type_traits>
#include <utility>
#include <vtr/exec/with_scope.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/memcached/testing/cache_server.hpp>
#include <vtr/net/network.hpp>

namespace vtr::memcached::testing {

namespace detail {

template <class Network, class Program>
using end_of = std::invoke_result_t<Program&, Network&, cache&, cache_server<Network>&>; // a task

template <class Network, class Program>
end_of<Network, Program> play(Network& net, cache_server<Network>& server, Program& program,
                              exec::open_scope& scope) {
  struct ends_server {
    exec::open_scope& scope;
    ~ends_server() { scope.cancel(); }
  } const behind{scope};
  scope.start(server.serve(scope));
  const std::string address = server.address();
  cache kept(net, {.address = address});
  co_return co_await program(net, kept, server);
}
template <class Network, class Program>
end_of<Network, Program> run_beside(Network& net, Program program) {
  cache_server<Network> server(net);
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return play(net, server, program, scope); });
}

} // namespace detail

// For net::run: `program(net, cache, server)`, which returns a task. What that gives, the run
// gives.
template <class Program>
auto beside(Program program) {
  return [program = std::move(program)](net::network auto& net) {
    return detail::run_beside(net, program);
  };
}

} // namespace vtr::memcached::testing
