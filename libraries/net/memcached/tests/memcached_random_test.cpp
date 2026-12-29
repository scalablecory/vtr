// Many callers at once, on two caches as on two cores, on a server that is slow, silent, started
// again and full, drawn by chance.
//
// Each key has a truth, a number that only one caller raises, which then removes the key. Everybody
// else asks, and when there is none reads the truth, takes some time, and fills. The promises,
// each checked for each call:
//   what is found      was once the truth of that key, whole, and is no older than the truth was at
//                      the last removal that was confirmed before the question
//   each call          ends within the cache's limit
// and at the end the cache works again within the time that it leaves a server alone.
//
// Not in it: a server that lies (memcached_trouble_test and the fuzz target), and a program
// without memory (memcached_memory_test). memcached_orders_test goes through the orders of few
// steps, all of them.
#include "world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/sim/search.hpp>
#include <vtr/sim/trial.hpp>

namespace {

using namespace world;

// How often each case came, over all runs.
struct tally {
  int found = 0, none = 0, kept = 0, not_kept = 0, removed = 0, unsure = 0, stopped = 0;
  int old_seen = 0, overtaken = 0, refused = 0, reopened = 0;
};

// What is known of one key.
struct key_state {
  std::uint64_t truth = 1;
  std::uint64_t sure = 0; // the truth at the last removal that was confirmed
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
  state.trial.must(number <= now.truth, "value {} was the truth once", number);
  state.trial.must(number >= sure_before, "key {} has value {}, and {} was sure", key, number,
                   sure_before);
  state.seen.old_seen += number < now.truth ? 1 : 0;
}
// A call that began then has just ended.
void in_time(const run_state& state, const place& here, time::instant from) {
  const time::duration took = here.now() - from;
  state.trial.must(took <= state.within, "a call took {}, and may take {}", took, state.within);
}

task<void> ask(run_state& state, place& here, std::size_t key, io::cancel_token stop) {
  const std::uint64_t sure = state.keys[key].sure;
  time::instant from = here.now();
  const auto got = co_await here.kept.get(name_of(key), stop);
  in_time(state, here, from);
  ++(got ? state.seen.found : state.seen.none);
  if (got) {
    look_at(state, key, sure, got.text());
    co_return;
  }
  const std::string value = value_of(key, state.keys[key].truth);
  if (state.one_of(2) == 0)
    (void)co_await here.wait(state.up_to(3_s));
  from = here.now();
  const bool kept = co_await here.kept.fill(got, value, 1_min, stop);
  in_time(state, here, from);
  ++(kept ? state.seen.kept : state.seen.not_kept);
}
task<void> change(run_state& state, place& here, std::size_t key, io::cancel_token stop) {
  key_state& mine = state.keys[key];
  ++mine.truth;
  if (state.one_of(2) == 0)
    (void)co_await here.wait(state.up_to(1_s));
  const time::instant from = here.now();
  const bool gone = co_await drops(here.kept, name_of(key), stop);
  in_time(state, here, from);
  if (gone)
    mine.sure = mine.truth;
  ++(gone ? state.seen.removed : state.seen.unsure);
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
    if (writes && state.one_of(3) != 0)
      co_await change(state, here, key, stop.token());
    else
      co_await ask(state, here, state.one_of(2) == 0 ? key : state.one_of(key_count), stop.token());
    state.seen.stopped += stop.requested() ? 1 : 0;
  }
}

// What becomes of the server meanwhile.
task<void> fate(run_state& state, place& here) {
  for (unsigned left = state.one_of(8); left != 0; --left) {
    (void)co_await here.wait(state.up_to(5_s));
    switch (state.one_of(6)) {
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
    case 4:
      here.server.still = state.one_of(2) == 0;
      here.server.still_connection =
          state.one_of(1 + static_cast<unsigned>(here.server.connections));
      (void)co_await here.wait(state.up_to(6_s));
      here.server.still = false;
      here.server.still_connection = 0;
      break;
    default:
      here.server.silent = true;
      (void)co_await here.wait(state.up_to(6_s));
      here.server.silent = false;
      here.server.hang_up(); // it has lost what came meanwhile
    }
  }
}

task<void> evening(run_state& state, place& here, place& there) {
  here.server.piece = 1 + state.one_of(20'000);
  const auto either = [&]() -> place& { return state.one_of(2) == 0 ? here : there; };
  co_await exec::with_scope([&](exec::open_scope& scope) {
    scope.start(fate(state, here));
    for (std::size_t key = 0; key < key_count; ++key)
      scope.start(caller(state, either(), key, true));
    for (unsigned i = state.one_of(20); i != 0; --i)
      scope.start(caller(state, either(), 0, false));
  });
  here.server.takes = {};
  here.server.full = false;
  (void)co_await here.wait(1_min);
  (void)co_await here.kept.get("wake");
  (void)co_await here.wait(3_s + state.within);
  (void)co_await here.kept.get("wake");
  (void)co_await here.wait(100_ms);
  const bool kept = co_await puts(here.kept, "last", "good", until_evicted);
  state.trial.must(kept, "a last call works");
  state.trial.must(here.server.open() <= 2, "{} connections are open", here.server.open());
  for (const place* const each : {&here, &there}) {
    const auto stats = each->kept.stats();
    state.seen.refused += static_cast<int>(stats.refused);
    state.seen.overtaken += static_cast<int>(stats.overtaken);
    state.seen.reopened += stats.opened > 1 ? 1 : 0;
  }
}

task<void> two_caches(made_up_network& net, server_type& server, run_state& state,
                      exec::open_scope& scope) {
  scope.start(server.serve(scope));
  {
    const std::string address = server.address();
    cache one(net, {.address = address, .within = state.within});
    cache two(net, {.address = address, .within = state.within});
    place here{net, server, one, scope};
    place there{net, server, two, scope};
    co_await evening(state, here, there);
  }
  scope.cancel();
}
task<void> in_scope(made_up_network& net, run_state& state) {
  server_type server(net);
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return two_caches(net, server, state, scope); });
}

void one_run(sim::trial& trial, tally& seen) {
  run_state state{.trial = trial, .seen = seen, .within = trial.between(20_ms, 2_s)};
  made_up_network net({.seed = trial.seed(), .in_pieces = trial.dice().below(2) == 0});
  net::run(net, [&](made_up_network& on) { return in_scope(on, state); });
}

} // namespace

TEST_CASE("memcached: nobody finds what was the truth before the last removal that was confirmed") {
  tally seen;
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  constexpr int runs = 40;
#else
  constexpr int runs = 100;
#endif
  CHECK(sim::search(runs, [&seen](sim::trial& trial) { one_run(trial, seen); }));
  // Each case was there, and not once. An old value is one whose removal was not confirmed yet.
  for (const int each : {seen.found, seen.none, seen.kept, seen.not_kept, seen.removed, seen.unsure,
                         seen.stopped, seen.old_seen, seen.overtaken, seen.refused, seen.reopened})
    CHECK(each >= runs / 10);
}
