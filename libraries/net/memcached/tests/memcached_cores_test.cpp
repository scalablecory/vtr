// A cache for each core of a program on every core, in a shop of the core's own (net::one_each).
#include "world.hpp"

#include <vtr/net/every_core.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/sync/guarded.hpp>

namespace {

using namespace world;

constexpr std::uint32_t most_cores = 3;
server_type* the_server = nullptr; // of the machine, which the cores share

// What a core has of its own.
struct shop {
  shop(auto& net, const std::string& address) : kept(net, {.address = address}) {}
  cache kept;
};
using count = sync::guarded<int>;

task<void> ask(shop& mine, count& found) {
  const auto got = co_await mine.kept.get("lamp");
  if (got && got.text() == "blue")
    found.with([](int& all) { ++all; });
}
// The first core has the server beside it, until all have asked.
task<void> asks(auto& net, shop& mine, count& found, count& ready, exec::open_scope& scope) {
  if (net.core().first())
    scope.start(the_server->serve(scope));
  co_await exec::with_scope([&](exec::open_scope& calls) {
    for (int i = 0; i < 5; ++i)
      calls.start(ask(mine, found));
  });
  (void)co_await net.loop().sleep_for(2_s); // a connection without an answer has ended by then
  ready.with([](int& all) { ++all; });
  while (ready.with([](int& all) { return all; }) < static_cast<int>(most_cores))
    (void)co_await net.loop().sleep_for(1_ms);
  scope.cancel();
}
task<void> each_core(auto& net, shop& mine, count& found, count& ready) {
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return asks(net, mine, found, ready, scope); });
}

struct outcome {
  std::size_t connections = 0;
  int found = 0;
  std::vector<std::string> told;
};
outcome run_shops(bool silent) {
  made_up_network machine;
  server_type server(machine);
  server.entries["lamp"] = {"blue"};
  server.silent = silent;
  the_server = &server;
  count found(0);
  count ready(0);
  net::testing::made_up_cores cores(machine, most_cores);
  cores.run([](auto& net, shop& mine, count& f, count& r) { return each_core(net, mine, f, r); },
            net::one_each<shop>(server.address()), found, ready);
  return {server.connections, found.with([](int& all) { return all; }), machine.told()};
}

} // namespace

TEST_CASE("memcached: each core's shop has a connection of its own, and all of them end") {
  const outcome all = run_shops(false);
  CHECK_EQ(all.connections, 3U);
  CHECK_EQ(all.found, 15);
  CHECK(all.told.empty());
}

TEST_CASE("memcached: the console hears once of a server that is away from every core") {
  const outcome all = run_shops(true);
  CHECK_EQ(all.connections, 3U);
  CHECK_EQ(all.found, 0);
  CHECK_EQ(all.told.size(), 1U);
}
