// A made_up_database behind a port of a program's own network, for the test of a program that
// uses postgres::database. It runs beside the program, in a scope of its loop:
//
//   postgres::testing::made_up_database knows;
//   knows.on("select name from products where id = $1", ...);
//   net::run(net, [&](auto& net) { return test(net, knows); });
//
//   task<void> test(auto& net, made_up_database& knows) {
//     postgres::testing::database_server server(net, knows);
//     co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> { ... });
//   }
//   // in the scope:
//   scope.start(server.serve(scope));
//   {
//     postgres::database shop(net, {.address = server.address(), .password = "..."});
//     ...
//   }
//   scope.cancel();
//
// What a statement does to its connection stands in its reply (made_up_database.hpp); what
// happens to all of them is said here. Hosted only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/network.hpp>
#include <vtr/postgres/testing/made_up_database.hpp>
#include <vtr/time/time.hpp>

namespace vtr::postgres::testing {

// The server: its port, its connections, and what goes wrong with all of them.
template <net::network Network>
class database_server {
public:
  // On a free port of this machine. `knows` stays as long as the server.
  database_server(Network& net, made_up_database& knows)
      : net_(&net), knows_(&knows),
        door_(net.listen(io::ipv6_endpoint(io::ipv6_address::loopback(), 0))) {}
  database_server(const database_server&) = delete;
  database_server& operator=(const database_server&) = delete;

  // For a database's config; the user is `shop`, and so is the database.
  [[nodiscard]] std::string address() const {
    return "shop@[::1]:" + std::to_string(door_.local_endpoint().port()) + "/shop";
  }
  // Serves until the scope is stopped, which ends all connections.
  task<void> serve(exec::open_scope& scope) {
    while (true) {
      auto next = co_await door_.accept(scope.token());
      if (!next)
        break;
      try {
        scope.start(visit(std::move(*next)));
      } catch (const out_of_space&) { // this client is hung up on, and the server goes on
      }
    }
    hang_up();
  }

  // How many connections it takes; the next one hears 53300 and is closed.
  std::size_t places = 100;
  // Takes connections and says nothing on them, from now on.
  bool silent = false;
  // How long a request to give a statement up is on its way inside of the server, which hangs up
  // on it when it has acted.
  time::duration cancels_take = {};
  // It hangs up on such a request and lets the statement run on.
  bool ignores_cancels = false;

  // Ends every connection now, as a server that is restarted without a word.
  void hang_up() {
    for (visitor& one : visitors_) {
      one.over.request_cancel();
      if (one.gives_up != nullptr)
        one.gives_up->request_cancel();
    }
  }
  // From every connection that there is now nothing comes any more, and nobody is told: as when
  // the machine lost its power, and came back.
  void vanish() {
    for (visitor& one : visitors_)
      one.vanished = true;
  }
  // Every connection forgets its prepared statements.
  void forget_statements() {
    for (visitor& one : visitors_)
      one.side.forget_statements();
  }

  // What was seen.
  std::size_t connections = 0; // so far, without those of `cancels` and those refused
  std::size_t refused = 0;
  std::size_t cancels = 0; // clients that wanted a statement to be given up
  std::size_t writes = 0;  // times that something came
  [[nodiscard]] std::size_t open() const { return visitors_.size(); }

private:
  struct visitor {
    visitor(made_up_database& knows, std::uint32_t its_number)
        : side(knows, its_number), number(its_number) {}
    server_side side;
    std::uint32_t number;
    bool vanished = false;
    io::cancel_source over;                // its reads
    io::cancel_source* gives_up = nullptr; // the statement that it works on
  };

  static task<bool> say(typename Network::stream_type& to, std::string text) {
    if (text.empty())
      co_return true;
    auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
    out.commit(static_cast<std::uint32_t>(text.size()));
    const auto done = co_await io::write_all(to, std::move(out), {}, io::write_option::flush);
    co_return done.status.has_value();
  }
  task<void> give_up(std::uint32_t number, io::cancel_token over) {
    ++cancels;
    if (cancels_take > time::duration::zero())
      (void)co_await net_->loop().sleep_for(cancels_take, over);
    if (ignores_cancels || over.requested())
      co_return;
    for (visitor& one : visitors_)
      if (one.number == number && one.gives_up != nullptr)
        one.gives_up->request_cancel();
  }

  task<void> visit(typename Network::stream_type stream) {
    const auto me = visitors_.emplace(visitors_.end(), *knows_, ++numbers_);
    try {
      co_await talk(stream, *me);
    } catch (const failure&) { // the client reset it
    }
    stream.close();
    visitors_.erase(me);
  }
  task<void> talk(typename Network::stream_type& stream, visitor& me) {
    std::vector<std::byte> room(65536);
    bool counted = false;
    while (!me.side.ended()) {
      const auto got = co_await stream.read(vtr::lease::borrow(room), me.over.token());
      if (!got.status || *got.status == 0)
        co_return;
      ++writes;
      if (silent || me.vanished)
        continue;
      std::string says = me.side.take({reinterpret_cast<const char*>(room.data()), *got.status});
      if (const auto number = me.side.cancels()) {
        co_await give_up(*number, me.over.token());
        co_return;
      }
      if (!counted) {
        counted = true;
        if (open() > places) {
          ++refused;
          (void)co_await say(stream, server_side::error_message(
                                         "53300", "sorry, too many clients already", {}, "FATAL"));
          co_return;
        }
        ++connections;
      }
      while (true) {
        const bool said = co_await say(stream, std::move(says));
        if (!said)
          co_return;
        if (me.side.works() == time::duration::zero())
          break;
        io::cancel_source gives_up;
        me.gives_up = &gives_up;
        (void)co_await net_->loop().sleep_for(me.side.works(), gives_up.token());
        me.gives_up = nullptr;
        if (me.over.requested())
          co_return;
        says = me.side.go_on(gives_up.requested());
      }
    }
  }

  Network* net_;
  made_up_database* knows_;
  typename Network::listener_type door_;
  std::list<visitor> visitors_;
  std::uint32_t numbers_ = 0;
};

} // namespace vtr::postgres::testing
