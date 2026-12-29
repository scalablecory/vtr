// Many callers at once on a server that is slow, silent, started again and full, drawn by chance.
//
// The promises, each checked for each call:
//   what is found      was put under that key, whole, and is not older than the last value (or
//                      remove) that the server said yes to before the question; but a value whose
//                      `set` gave false or was stopped may turn up at any later time
//   each call          ends within the cache's limit
// and at the end the cache works again within the time that it leaves a server alone.
//
// Not in it: a server that lies (memcached_trouble_test and the fuzz target), and a program
// without memory (memcached_memory_test).
#include "world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/sim/search.hpp>
#include <vtr/sim/trial.hpp>

namespace {

using namespace world;

// How often each case came, over all runs.
struct tally {
  int found = 0, none = 0, kept = 0, not_kept = 0, removed = 0, stopped = 0;
  int unsure_seen = 0, refused = 0, reopened = 0;
};

// What is known of one key. Only one caller writes it, so its values have an order.
struct key_state {
  std::uint64_t next = 1; // the number of the next value
  std::uint64_t sure = 0; // the server has none that is older, but the unsure ones
  std::set<std::uint64_t> unsure = {};
};

constexpr std::size_t key_count = 4;

struct run_state {
  sim::trial& trial;
  tally& seen;
  time::duration within;
  std::array<key_state, key_count> keys = {};

  // One of so many, from 0.
  [[nodiscard]] unsigned one_of(unsigned count) const {
    return static_cast<unsigned>(trial.dice().below(count));
  }
  [[nodiscard]] time::duration up_to(time::duration most) const {
    return trial.between(time::duration::zero(), most);
  }
};

std::string name_of(std::size_t key) { return "key" + std::to_string(key); }
// A value says what it is, at both ends, in a size of its own.
std::string value_of(std::size_t key, std::uint64_t number) {
  const std::string mark = std::to_string(key) + ":" + std::to_string(number) + ";";
  return mark + std::string(number * 7919 % 9000, '.') + mark;
}

void look_at(const run_state& state, std::size_t key, std::uint64_t sure_before,
             std::string_view got) {
  const std::size_t colon = got.find(':');
  state.trial.must(colon != std::string_view::npos, "a value has its mark");
  const std::uint64_t number =
      std::stoull(std::string(got.substr(colon + 1, got.find(';') - colon - 1)));
  state.trial.must(got == value_of(key, number), "value {} of key {} is whole", number, key);
  const key_state& now = state.keys[key];
  state.trial.must(number < now.next, "value {} was put there", number);
  const bool unsure = now.unsure.contains(number);
  state.trial.must(number >= sure_before || unsure, "key {} has value {}, and {} was sure", key,
                   number, sure_before);
  state.seen.unsure_seen += unsure ? 1 : 0;
}

task<void> ask(run_state& state, place& here, std::size_t key, io::cancel_token stop) {
  const std::uint64_t sure = state.keys[key].sure;
  const auto got = co_await here.kept.get(name_of(key), stop);
  ++(got ? state.seen.found : state.seen.none);
  if (got)
    look_at(state, key, sure, got->text());
}
task<void> change(run_state& state, place& here, std::size_t key, io::cancel_token stop) {
  key_state& mine = state.keys[key];
  if (state.one_of(4) == 0) {
    const bool gone = co_await drops(here.kept, name_of(key), stop);
    if (gone)
      mine.sure = mine.next;
    state.seen.removed += gone ? 1 : 0;
    co_return;
  }
  const std::uint64_t number = mine.next++;
  mine.unsure.insert(number); // while it is on its way
  const std::string value = value_of(key, number);
  const bool kept =
      co_await puts(here.kept, {.key = name_of(key), .value = value, .keep_for = 1_min}, stop);
  ++(kept ? state.seen.kept : state.seen.not_kept);
  if (!kept)
    co_return;
  mine.unsure.erase(number);
  mine.sure = number;
}

// `writes`: the only one that changes `key`.
task<void> caller(run_state& state, place& here, std::size_t key, bool writes) {
  for (unsigned left = 1 + state.one_of(20); left != 0; --left) {
    if (state.one_of(3) != 0)
      (void)co_await here.wait(state.up_to(2_s));
    io::cancel_source stop;
    const exec::executor::deadline limit(
        here.net.loop(), stop,
        here.now() + (state.one_of(5) == 0 ? state.up_to(1_s) : time::hours(1)));
    const time::instant from = here.now();
    if (writes && state.one_of(3) != 0)
      co_await change(state, here, key, stop.token());
    else
      co_await ask(state, here, state.one_of(2) == 0 ? key : state.one_of(key_count), stop.token());
    state.seen.stopped += stop.requested() ? 1 : 0;
    const time::duration took = here.now() - from;
    state.trial.must(took <= state.within, "a call took {}, and may take {}", took, state.within);
  }
}

// What becomes of the server meanwhile.
task<void> fate(run_state& state, place& here) {
  for (unsigned left = state.one_of(8); left != 0; --left) {
    (void)co_await here.wait(state.up_to(5_s));
    switch (state.one_of(5)) {
    case 0:
      here.server.hang_up();
      break;
    case 1:
      here.server.vanish();
      break;
    case 2:
      here.server.full = !here.server.full;
      break;
    case 3:
      // What it is slow with can be overtaken by what comes on the next connection.
      here.server.takes = state.up_to(5_s);
      (void)co_await here.wait(state.up_to(4_s));
      if (state.one_of(2) == 0)
        here.server.takes = {};
      break;
    default:
      here.server.silent = true;
      (void)co_await here.wait(state.up_to(6_s));
      here.server.silent = false;
      here.server.hang_up(); // it has lost what came meanwhile
    }
  }
}

task<void> evening(run_state& state, place& here) {
  here.server.piece = 1 + state.one_of(20'000);
  co_await exec::with_scope([&](exec::open_scope& scope) {
    scope.start(fate(state, here));
    for (std::size_t key = 0; key < key_count; ++key)
      scope.start(caller(state, here, key, true));
    for (unsigned i = state.one_of(20); i != 0; --i)
      scope.start(caller(state, here, 0, false));
  });
  here.server.takes = {};
  here.server.full = false;
  (void)co_await here.wait(1_min);
  (void)co_await here.kept.get("wake");
  (void)co_await here.wait(1_s + state.within);
  (void)co_await here.kept.get("wake");
  (void)co_await here.wait(100_ms);
  const bool kept =
      co_await puts(here.kept, {.key = "last", .value = "good", .keep_for = until_evicted});
  state.trial.must(kept, "a last call works");
  state.trial.must(here.server.open() <= 1, "{} connections are open", here.server.open());
  const auto stats = here.kept.stats();
  state.seen.refused += static_cast<int>(stats.refused);
  state.seen.reopened += static_cast<int>(stats.opened) - 1;
}

void one_run(sim::trial& trial, tally& seen) {
  run_state state{.trial = trial, .seen = seen, .within = trial.between(100_ms, 2_s)};
  made_up_network net({.seed = trial.seed(), .in_pieces = trial.dice().below(2) == 0});
  net::run(net, [&](made_up_network& on) -> task<void> {
    return [](made_up_network& at, run_state& in) -> task<void> {
      server_type server(at);
      const auto part = [](made_up_network& n, server_type& s, run_state& r,
                           exec::open_scope& scope) -> task<void> {
        scope.start(s.serve(scope));
        {
          const std::string address = s.address();
          cache kept(n, {.address = address, .within = r.within});
          place here{n, s, kept, scope};
          co_await evening(r, here);
        }
        scope.cancel();
      };
      co_await exec::with_scope(
          [&](exec::open_scope& scope) { return part(at, server, in, scope); });
    }(on, state);
  });
}

} // namespace

TEST_CASE("memcached: what each of many callers finds is what was put there last, or unsure") {
  tally seen;
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  constexpr int runs = 40;
#else
  constexpr int runs = 100;
#endif
  CHECK(sim::search(runs, [&seen](sim::trial& trial) { one_run(trial, seen); }));
  // Each case was there, and not once. A value that was overtaken by a later one, and is found
  // all the same, comes twice in 300 runs.
  for (const int each : {seen.found, seen.none, seen.kept, seen.not_kept, seen.removed,
                         seen.stopped, seen.unsure_seen, seen.refused, seen.reopened})
    CHECK(each >= runs / 10);
}
