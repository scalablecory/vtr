// A cache, the made-up server behind it and the network between them.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/memcached/testing/cache_server.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace world {

using namespace vtr;
using memcached::cache;
using memcached::error;
using memcached::trouble;
using memcached::until_evicted;
using net::testing::made_up_network;
using server_type = memcached::testing::cache_server<made_up_network>;

// What a test has.
struct place {
  made_up_network& net;
  server_type& server;
  cache& kept;
  exec::open_scope& scope;

  // Lets that much time pass.
  auto wait(time::duration time) const { return net.loop().sleep_for(time); }
  [[nodiscard]] time::instant now() const { return net.loop().now(); }
};
using act = task<void> (*)(place&);

struct settings {
  time::duration within = 1_s;
  std::size_t largest_value = 1024 * 1024;
};

inline task<void> play(made_up_network& net, server_type& server, const settings& how, act part,
                       exec::open_scope& scope) {
  scope.start(server.serve(scope));
  {
    const std::string address = server.address();
    cache kept(net, {.address = address, .within = how.within, .largest_value = how.largest_value});
    place here{net, server, kept, scope};
    co_await part(here);
  }
  scope.cancel();
}
inline task<void> stage(made_up_network& net, settings how, act part) {
  server_type server(net);
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return play(net, server, how, part, scope); });
}

// Runs a test's part, a coroutine without captures. Gives what the console was told.
inline std::vector<std::string> run(act part, const settings& how = {}) {
  made_up_network net;
  net::run(net, [&](made_up_network& on) { return stage(on, how, part); });
  return net.told();
}

// A value as the test's own text, or "none". One command, whatever is there.
inline task<std::string> text_of(cache& from, std::string_view key, io::cancel_token stop = {}) {
  const auto got = co_await from.find(key, stop);
  co_return got ? std::string(got.text()) : "none";
}
// Asks for it, and puts it there when there is none. Whether the server has it now.
inline task<bool> puts(cache& to, memcached::key_text key, memcached::value_view value,
                       memcached::keep_time keep_for, io::cancel_token stop = {}) {
  const auto none = co_await to.get(key, stop);
  co_return co_await to.fill(none, value, keep_for, stop);
}
// Whether it is gone for sure.
inline task<bool> drops(cache& from, memcached::key_text key, io::cancel_token stop = {}) {
  const memcached::removal is = co_await from.remove(key, stop);
  co_return is == memcached::removal::gone;
}
// For calls that run beside others.
inline task<void> note(std::string& out, cache& from, std::string_view key,
                       io::cancel_token stop = {}) {
  out = co_await text_of(from, key, stop);
}

} // namespace world
