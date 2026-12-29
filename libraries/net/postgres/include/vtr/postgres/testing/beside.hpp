// The test of a program that uses postgres::database, with a server that the test makes up:
//
//   postgres::testing::made_up_database knows;
//   knows.on("select count(*) from goods", {{"count", 20}},
//            [](const auto&) { return reply::of({{whole_number(3)}}); });
//   net::testing::made_up_network net;
//   net::run(net, beside(knows, [](postgres::database& shop) { return count_goods(shop); }));
//
// A program that makes its database itself is `[](auto& net, std::string_view address) {...}`.
// net::testing::expect_failure takes the same. The server is there while the program runs, on
// a port of the network's own machine, and ends its connections behind it. What goes wrong is in
// its replies (reply.hpp); for a server that hangs up on everybody or falls silent, use a
// database_server. Hosted only.
#pragma once

#include <concepts>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/network.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/postgres/testing/database_server.hpp>
#include <vtr/postgres/testing/made_up_database.hpp>

namespace vtr::postgres::testing {

namespace detail {

template <class Network, class Program>
using end_of = std::invoke_result_t<Program&, Network&, std::string_view>; // a task

template <class Network, class Program>
end_of<Network, Program> play(Network& net, database_server<Network>& server, Program& program,
                              std::string_view address, exec::open_scope& scope) {
  struct ends_server {
    exec::open_scope& scope;
    ~ends_server() { scope.cancel(); }
  } const behind{scope};
  scope.start(server.serve(scope));
  co_return co_await program(net, address);
}
template <class Network, class Program>
end_of<Network, Program> run_beside(Network& net, made_up_database& knows, Program program) {
  database_server<Network> server(net, knows);
  const std::string address = server.address();
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return play(net, server, program, address, scope); });
}

// Makes the database for a program that takes one.
template <class Program>
struct with_database {
  Program program;
  template <class Network>
  std::invoke_result_t<Program&, database&> operator()(Network& net, std::string_view address) {
    database made(net, {.address = address, .password = password});
    co_return co_await program(made);
  }
  std::string_view password;
};

} // namespace detail

// For net::run: `program(database)` or `program(net, address)`, which returns a task, with that
// server beside it. What the task gives, the run gives. `knows` stays until the end of the run.
template <class Program>
auto beside(made_up_database& knows, Program program) {
  return [&knows, program = std::move(program)](net::network auto& net) {
    if constexpr (std::invocable<Program&, database&>)
      return detail::run_beside(net, knows,
                                detail::with_database<Program>{program, knows.password});
    else
      return detail::run_beside(net, knows, program);
  };
}

} // namespace vtr::postgres::testing
