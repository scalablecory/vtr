// A database, the made-up server behind it and the network between them, for the tests of the
// finished layer.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/postgres/testing/database_server.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace world {

using namespace vtr;
using net::testing::made_up_network;
using postgres::error;
using postgres::testing::given_values;
using postgres::testing::made_up_database;
using postgres::testing::reply;
using postgres::testing::whole_number;
using server_type = postgres::testing::database_server<made_up_network>;

struct product {
  std::int64_t id;
  std::string_view name;
};

// The statements of the tests. `takes`, `lost` and `refused` are for whoever wants trouble.
inline constexpr char find_product[] = "select id, name from products where id = $1";
inline constexpr char all_products[] = "select id, name from products order by id";
inline constexpr char count_products[] = "select count(*) from products";
inline constexpr char add_order[] = "insert into orders (who) values ($1) returning id";
inline constexpr char take_one[] = "update stock set left = left - 1 where id = $1";
inline constexpr char slow_read[] = "select id, name from products where slow = $1"; // $1 s
inline constexpr char slow_write[] = "update stock set slow = $1";                   // $1 s
inline constexpr char cut_read[] = "select id, name from products where cut = $1";
inline constexpr char cut_write[] = "update stock set cut = $1";

inline void teach(made_up_database& knows) {
  const auto products = {postgres::testing::column_type{"id", 20}, {"name", 25}};
  const auto lamp = [](std::int64_t id) {
    return reply::row{whole_number(id), "lamp " + std::to_string(id)};
  };
  knows.on(find_product, products, [=](const given_values& values) {
    const std::int64_t id = values.whole(0);
    return id > 1'000'000 ? reply{} : reply::of({lamp(id)});
  });
  knows.on(all_products, products,
           [=](const given_values&) { return reply::of({lamp(1), lamp(2), lamp(3)}); });
  knows.on(count_products, {{"count", 20}},
           [](const given_values&) { return reply::of({{whole_number(3)}}); });
  knows.on(add_order, {{"id", 20}}, [](const given_values& values) {
    if (values.whole(0) < 0)
      return reply::refuse("23503", "there is no such customer", "orders_who_fkey");
    auto made = reply::of({{whole_number(values.whole(0) + 1000)}});
    made.tag = "INSERT 0 1";
    return made;
  });
  knows.on(take_one, {}, [](const given_values& values) {
    return values.whole(0) < 0 ? reply::refuse("23514", "none left", "stock_left_check")
                               : reply::done("UPDATE 1");
  });
  knows.on(slow_read, products, [=](const given_values& values) {
    auto made = reply::of({lamp(values.whole(0))});
    made.takes = time::seconds(values.whole(0));
    return made;
  });
  knows.on(slow_write, {}, [](const given_values& values) {
    auto made = reply::done("UPDATE 1");
    made.takes = time::seconds(values.whole(0));
    return made;
  });
  knows.on(cut_read, products, [](const given_values&) { return reply{.ends = true}; });
  knows.on(cut_write, {}, [](const given_values&) { return reply{.ends = true}; });
}

// What a test has.
struct place {
  made_up_network& net;
  made_up_database& knows;
  server_type& server;
  postgres::database& shop;
  exec::open_scope& scope;

  // Lets that much time pass.
  auto wait(time::duration time) const { return net.loop().sleep_for(time); }
};
using act = task<void> (*)(place&);

struct settings {
  std::uint32_t connections = 4;
  time::duration within = 30_s;
  std::string password = {}; // of the program; `knows` has the server's
  std::size_t places = 100;  // of the server
};

inline task<void> play(made_up_network& net, made_up_database& knows, server_type& server,
                       const settings& how, act part, exec::open_scope& scope) {
  scope.start(server.serve(scope));
  {
    const std::string address = server.address();
    postgres::database shop(net, {.address = address,
                                  .password = how.password,
                                  .connections = how.connections,
                                  .within = how.within});
    place here{net, knows, server, shop, scope};
    co_await part(here);
  }
  scope.cancel();
}
inline task<void> stage(made_up_network& net, made_up_database& knows, settings how, act part) {
  server_type server(net, knows);
  server.places = how.places;
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return play(net, knows, server, how, part, scope); });
}

// Runs a test's part, a coroutine without captures, with a database that knows the statements
// above.
inline void run(act part, const settings& how, made_up_database& knows) {
  teach(knows);
  made_up_network net;
  net::run(net, [&](made_up_network& on) { return stage(on, knows, how, part); });
}
inline void run(act part, const settings& how = {}) {
  made_up_database knows;
  run(part, how, knows);
}

// The error of this library that a call ends with; nothing when it ends well.
template <class T>
task<std::optional<error>> error_of(task<T> call) {
  try {
    (void)co_await std::move(call);
  } catch (const failure& thrown) {
    for (int code = 0; code <= static_cast<int>(error::kept_unread); ++code)
      if (thrown.is(static_cast<error>(code)))
        co_return static_cast<error>(code);
    throw;
  }
  co_return std::nullopt;
}
template <>
inline task<std::optional<error>> error_of(task<void> call) {
  try {
    co_await std::move(call);
  } catch (const failure& thrown) {
    for (int code = 0; code <= static_cast<int>(error::kept_unread); ++code)
      if (thrown.is(static_cast<error>(code)))
        co_return static_cast<error>(code);
    throw;
  }
  co_return std::nullopt;
}

// How often the server ran a statement.
inline std::size_t times(const place& here, std::string_view text) {
  return static_cast<std::size_t>(std::ranges::count(here.knows.log, text));
}

// What became of a call, for one that runs beside others.
struct outcome {
  bool over = false;
  std::optional<error> failure;
};
template <class T>
task<void> note(outcome& out, task<T> call) {
  out.failure = co_await error_of(std::move(call));
  out.over = true;
}

// A call with a token; `gave` is whether it gave something.
template <class T>
task<void> note_stopped(bool& gave, task<std::optional<T>> call) {
  const auto got = co_await std::move(call);
  gave = got.has_value();
}
inline task<void> stop_after(place& here, time::duration time, io::cancel_source& stop) {
  (void)co_await here.wait(time);
  stop.request_cancel();
}

// A frame that a test can destroy while it is suspended, as a program may with a task that it owns.
// No server of the tree does it to a handler: a request's token is asked, and its end waited for.
class held {
public:
  struct promise_type : async_frame {
    held get_return_object() {
      return held(std::coroutine_handle<promise_type>::from_promise(*this));
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() { throw; }
  };
  explicit held(std::coroutine_handle<promise_type> frame) noexcept : frame_(frame) {}
  held(held&& from) noexcept : frame_(std::exchange(from.frame_, {})) {}
  held& operator=(held&& from) noexcept {
    std::swap(frame_, from.frame_);
    return *this;
  }
  ~held() { destroy(); }
  void destroy() noexcept {
    if (frame_)
      std::exchange(frame_, {}).destroy();
  }
  [[nodiscard]] bool done() const noexcept { return !frame_ || frame_.done(); }

private:
  std::coroutine_handle<promise_type> frame_;
};
inline held hold(task<void> what) { co_await std::move(what); }

} // namespace world
