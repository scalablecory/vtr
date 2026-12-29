// Every order in which programs on several cores can ask, read, change, remove and fill, with the
// server standing still for each stretch of it, on one connection or on all: once a removal that
// followed a change was confirmed, what was read before the change is not found any more.
//
// A reader asks its cache, reads the truth, and fills. A writer changes the truth, and removes. A
// run is one order of their steps, one after the other: what overlaps in time is there through the
// connection that stands still, on which a command is done when that goes on, also after the
// client has given the connection up.
#include "world.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace {

using namespace world;

// Letters are steps: `g` a reader's get, `l` its reading of the truth, `f` its fill; the second
// reader has the capitals. `w` changes the truth, `r` removes.
struct plan {
  std::string order;
  // The server stands still from before this step to behind that one. None: it never does.
  std::size_t from = 0, to = 0;
  std::size_t connection = 0; // that one alone, by its number; 0: all
  bool gives_up = false;      // the connection has ended before the server goes on
  [[nodiscard]] bool is_still() const { return to > from; }
};
struct outcome {
  bool removed = false; // confirmed
  bool stale = false;   // what is found at the end is not the truth
  bool found = false;
  std::size_t filled = 0, overtaken = 0;
};

struct reader {
  cache kept;
  std::optional<memcached::fillable> none = {};
  std::string read = {};
};

task<void> warm(cache& one) { (void)co_await one.get("warm"); }

// Everything that can change while the steps run.
struct stage_of {
  made_up_network& net;
  server_type& server;
  reader& first;
  reader& second;
  cache& writers;
  std::string truth = "old";
};
task<void> step(stage_of& on, char what, outcome& out) {
  reader& who = what >= 'a' ? on.first : on.second;
  switch (what) {
  case 'g':
  case 'G':
    who.none = co_await who.kept.get("lamp");
    break;
  case 'l':
  case 'L':
    who.read = on.truth;
    break;
  case 'f':
  case 'F':
    if (co_await who.kept.fill(*who.none, who.read, 1_min))
      ++out.filled;
    break;
  case 'w':
    on.truth = "new";
    break;
  default:
    out.removed = co_await on.writers.remove("lamp") == memcached::removal::gone;
  }
}
task<void> play_steps(stage_of& on, const plan& how, outcome& out) {
  co_await warm(on.first.kept);
  co_await warm(on.writers);
  co_await warm(on.second.kept);
  const auto stand = [&](bool still) {
    on.server.still = still && how.connection == 0;
    on.server.still_connection = still ? how.connection : 0;
  };
  for (std::size_t i = 0; i < how.order.size(); ++i) {
    if (how.is_still() && i == how.from)
      stand(true);
    if (how.is_still() && i == how.to) {
      if (how.gives_up)
        (void)co_await on.net.loop().sleep_for(5_s);
      stand(false);
      (void)co_await on.net.loop().sleep_for(10_ms);
    }
    co_await step(on, how.order[i], out);
  }
  if (how.gives_up)
    (void)co_await on.net.loop().sleep_for(5_s);
  stand(false);
  (void)co_await on.net.loop().sleep_for(10_ms);
  const auto* const left = on.server.find("lamp");
  out.found = left != nullptr;
  out.stale = left != nullptr && left->value != on.truth;
  out.overtaken = on.first.kept.stats().overtaken + on.second.kept.stats().overtaken;
}
task<void> with_caches(made_up_network& net, server_type& server, const plan& how, outcome& out,
                       exec::open_scope& scope) {
  scope.start(server.serve(scope));
  {
    const std::string address = server.address();
    reader first{.kept = {net, {.address = address}}};
    reader second{.kept = {net, {.address = address}}};
    cache writers(net, {.address = address});
    stage_of on{net, server, first, second, writers};
    co_await play_steps(on, how, out);
  }
  scope.cancel();
}
task<void> in_scope(made_up_network& net, const plan& how, outcome& out) {
  server_type server(net);
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return with_caches(net, server, how, out, scope); });
}
outcome run_plan(const plan& how) {
  made_up_network net;
  outcome out;
  net::run(net, [&](made_up_network& on) { return in_scope(on, how, out); });
  return out;
}

// How often each came.
struct tally {
  std::size_t runs = 0, removed = 0, unsure = 0, stale_unsure = 0, found = 0, overtaken = 0;
};
// False: a run broke the promise, which is printed.
bool holds(const plan& how, tally& seen) {
  const outcome got = run_plan(how);
  ++seen.runs;
  ++(got.removed ? seen.removed : seen.unsure);
  seen.stale_unsure += got.stale && !got.removed ? 1 : 0;
  seen.found += got.found ? 1 : 0;
  seen.overtaken += got.overtaken;
  if (!got.stale || !got.removed)
    return true;
  CHECK_EQ(how.order + " still from " + std::to_string(how.from) + " to " + std::to_string(how.to) +
               " on " + std::to_string(how.connection) + (how.gives_up ? ", given up" : ""),
           "nothing old");
  return false;
}

// Calls `each` with every order in which these three can interleave; it gives false to end.
template <class Each>
void every_order(std::string_view a, std::string_view b, std::string_view c, const Each& each) {
  // Which of them has each step: the steps of one keep their own order.
  std::string whose =
      std::string(a.size(), '0') + std::string(b.size(), '1') + std::string(c.size(), '2');
  do {
    std::string order;
    std::size_t at[3] = {};
    const std::string_view parts[3] = {a, b, c};
    for (const char one : whose) {
      const auto who = static_cast<std::size_t>(one - '0');
      order += parts[who][at[who]++];
    }
    if (!each(order))
      return;
  } while (std::ranges::next_permutation(whose).found);
}

} // namespace

TEST_CASE("memcached: nothing old is found behind a removal, wherever the server stands still") {
  tally seen;
  every_order("glf", "wr", "", [&](const std::string& order) {
    for (std::size_t from = 0; from < order.size(); ++from)
      for (std::size_t to = from + 1; to <= order.size(); ++to)
        for (std::size_t connection = 0; connection <= 2; ++connection)
          for (const bool gives_up : {false, true})
            if (!holds({order, from, to, connection, gives_up}, seen))
              return false;
    return true;
  });
  CHECK_EQ(seen.runs, 10U * 15 * 3 * 2);
  // Each way to end was there.
  CHECK(seen.removed > 100);
  CHECK(seen.unsure > 100);
  CHECK(seen.found > 20);
  CHECK(seen.overtaken > 10);
  // Every removal here is done sooner or later, also those that were not confirmed.
  CHECK_EQ(seen.stale_unsure, 0U);
}

TEST_CASE("memcached: nothing old is found behind a removal, whichever of two readers fills") {
  tally seen;
  every_order("glf", "wr", "GLF", [&](const std::string& order) {
    return holds({.order = order}, seen) &&
           holds({order, 1, order.size(), 1, true}, seen); // the first reader's connection
  });
  CHECK_EQ(seen.runs, 2U * 560);
  CHECK(seen.found > 100);
  CHECK(seen.overtaken > 100);
}
