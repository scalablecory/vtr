// Many callers at once on a server that ends connections, statements and commits in every way it
// can, drawn by chance: what each caller was told is compared with what the server has kept.
//
// The promises, each checked for each call:
//   told that it was done             it is kept, once
//   told that it failed               it is not kept, now or later
//   maybe_done, kept_unread, stopped  either
//   a read                            the row that it asked for, and no other's
//   each call                         ends within the database's limit
// and at the end: no connection is lent, there are not more than were allowed, and a call
// works.
//
// Not in it: a server that lies (postgres_session_test and the fuzz target), a program without
// memory (postgres_memory_test), and a server behind a pooler.
#include "world.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/io/within.hpp>
#include <vtr/postgres/batch.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/sim/trial.hpp>

namespace {

using namespace world;

constexpr char put_thing[] = "insert into things (id) values ($1)";
constexpr char put_thing_and_ask[] = "insert into things (id) values ($1) returning id";
constexpr char get_thing[] = "select id from things where id = $1";

// What callers were told of a thing that they put there.
enum class word : std::uint8_t { kept, not_kept, nobody_knows };

// How often each case came, over all runs.
struct tally {
  std::array<int, static_cast<std::size_t>(error::kept_unread) + 1> errors{};
  std::array<int, 3> words{};
  std::array<int, 4> ends{}; // of transactions: commit apart, commit beside, rollback, dropped
  int reads = 0, stopped = 0, cancels = 0, unreachable = 0;
  int batches = 0, stopped_batches = 0;
  int torn_batches = 0; // some of their statements failed, and others did not
};

struct run_state {
  sim::trial& trial;
  tally& seen;
  time::duration within;
  bool calm = false; // the server does everything well from now on

  // The server's side.
  std::map<std::int64_t, int> kept = {}; // how often
  // By connection, until its commit.
  std::map<std::uint32_t, std::vector<std::int64_t>> open = {};

  // The callers' side.
  std::int64_t next = 0;
  std::map<std::int64_t, word> told = {};

  // One of so many, from 0.
  [[nodiscard]] unsigned one_of(unsigned count) const {
    return static_cast<unsigned>(trial.dice().below(count));
  }
  [[nodiscard]] bool chance(unsigned percent) const { return !calm && one_of(100) < percent; }
  [[nodiscard]] time::duration up_to(time::duration most) const {
    return trial.between(time::duration::zero(), most);
  }
};

void teach_things(made_up_database& knows, run_state& state) {
  const auto trouble = [&state](reply& made) {
    if (state.chance(15))
      made.takes = state.up_to(3_s);
    if (state.chance(4))
      made.ends = true;
    if (state.chance(4))
      made.does = {}; // it ends, or is refused, before it is done
  };
  const auto put = [&state, trouble](const given_values& values) {
    const std::int64_t id = values.whole(0);
    reply made = reply::of({{whole_number(id)}});
    made.tag = "INSERT 0 1";
    made.does = [&state, id, connection = values.connection](char status) {
      state.trial.note("connection {}: thing {}, {}", connection, id,
                       status == 'I' ? "alone" : "in a transaction");
      if (status == 'I')
        ++state.kept[id];
      else
        state.open[connection].push_back(id);
    };
    trouble(made);
    if (!made.does && !made.ends)
      made = reply::refuse("23505", "there is one");
    return made;
  };
  knows.on(put_thing_and_ask, {{"id", 20}}, put);
  knows.on(put_thing, {}, [put](const given_values& values) {
    reply made = put(values);
    made.rows.clear();
    return made;
  });
  knows.on(get_thing, {{"id", 20}}, [trouble](const given_values& values) {
    reply made = reply::of({{whole_number(values.whole(0))}});
    trouble(made);
    return made;
  });
  knows.on("commit", {}, [&state, trouble](const given_values& values) {
    reply made;
    made.does = [&state, connection = values.connection](char status) {
      state.trial.note("connection {}: commit, {}", connection,
                       status == 'T' ? "kept" : "but it had failed");
      if (status == 'T')
        for (const std::int64_t id : state.open[connection])
          ++state.kept[id];
      state.open.erase(connection);
    };
    trouble(made);
    if (!made.does && !made.ends)
      made = reply::refuse("40001", "somebody else was first");
    if (!made.does)
      made.does = [&state, connection = values.connection](char) { state.open.erase(connection); };
    return made;
  });
  knows.on("rollback", {}, [&state](const given_values& values) {
    reply made;
    made.does = [&state, connection = values.connection](char) { state.open.erase(connection); };
    return made;
  });
}

// What a failure says of the statement.
word word_of(run_state& state, const failure& thrown) {
  for (int code = 0; code <= static_cast<int>(error::kept_unread); ++code)
    if (thrown.is(static_cast<error>(code))) {
      ++state.seen.errors[static_cast<std::size_t>(code)];
      const auto which = static_cast<error>(code);
      state.trial.note("a call fails: {}", thrown.what());
      state.trial.must(which != error::broken_protocol && which != error::unlike_struct,
                       "an honest server is understood: {}", thrown.what());
      return which == error::maybe_done || which == error::kept_unread ? word::nobody_knows
                                                                       : word::not_kept;
    }
  ++state.seen.unreachable;
  return word::not_kept;
}
void note_told(run_state& state, std::int64_t id, word what) {
  constexpr std::array words{"kept", "not kept", "maybe kept"};
  state.trial.note("a caller hears that thing {} is {}", id, words[static_cast<std::size_t>(what)]);
  // Of two sayings the one that says less counts only when it is the only one.
  const auto [at, fresh] = state.told.emplace(id, what);
  if (!fresh && at->second == word::nobody_knows)
    at->second = what;
  else if (!fresh && what != word::nobody_knows)
    state.trial.must(at->second == what, "thing {} is told in one way", id);
}

// One statement that writes, alone or in a transaction. In a transaction its good end says
// nothing yet: the commit's does.
template <class Where>
task<void> put_one(run_state& state, place& here, Where& where, std::int64_t id, bool alone) {
  io::cancel_source stop;
  const bool stops = state.chance(20);
  const time::duration patience = state.up_to(2_s);
  const auto begin = here.net.loop().now();
  const auto stopper = [](place& at, io::cancel_source& out, bool will,
                          time::duration after) -> task<void> {
    if (!will)
      co_return;
    (void)co_await at.wait(after);
    out.request_cancel();
  };
  const auto asks = [](run_state& in, Where& on, std::int64_t thing, bool single, bool with_rows,
                       io::cancel_token token) -> task<void> {
    std::optional<word> says;
    try {
      bool gave = false;
      if (with_rows) {
        const auto back = co_await on.template one<std::int64_t>(put_thing_and_ask, thing, token);
        gave = back.has_value();
        if (gave)
          in.trial.must(back->has_value() && **back == thing, "thing {} hears of itself", thing);
      } else {
        const auto count = co_await on.execute(put_thing, thing, token);
        gave = count.has_value();
        if (gave)
          in.trial.must(*count == 1, "one row for thing {}", thing);
      }
      if (!gave) {
        ++in.seen.stopped;
        says = word::nobody_knows;
      } else if (single) {
        says = word::kept;
      }
    } catch (const failure& thrown) {
      says = word_of(in, thrown);
    }
    if (says)
      note_told(in, thing, *says);
  };
  co_await vtr::when_all(asks(state, where, id, alone, state.chance(50), stop.token()),
                         stopper(here, stop, stops, patience));
  const auto took = here.net.loop().now() - begin;
  state.trial.must(took <= std::max(state.within, patience) + 1_ms, "thing {} took {}, within {}",
                   id, took, state.within);
}

task<void> read_one(run_state& state, place& here) {
  const std::int64_t id = ++state.next;
  try {
    const auto found = co_await here.shop.one<std::int64_t>(get_thing, id);
    state.trial.must(found.has_value() && *found == id, "a read of {} gets its own row", id);
    ++state.seen.reads;
  } catch (const failure& thrown) {
    (void)word_of(state, thrown);
  }
}

// Many at once, reads and writes among each other: each answer keeps the promises by itself.
task<void> ask_a_batch(run_state& state, place& here) {
  alloc::page_supply pages;
  alloc::arena mine(pages);
  postgres::batch asks(here.shop, mine);
  struct asked_thing {
    std::int64_t id;
    postgres::answer<std::optional<std::int64_t>> row; // of a read, or a write that asks
    postgres::answer<std::uint64_t> count;
    unsigned kind;
  };
  std::vector<asked_thing> all(1 + state.one_of(state.chance(20) ? 150 : 6));
  for (asked_thing& each : all) {
    each.id = ++state.next;
    each.kind = state.one_of(3);
    if (each.kind == 0)
      each.row = asks.one<std::int64_t>(get_thing, each.id);
    else if (each.kind == 1)
      each.row = asks.one<std::int64_t>(put_thing_and_ask, each.id);
    else
      each.count = asks.execute(put_thing, each.id);
  }
  const time::duration patience = state.chance(20) ? state.up_to(2_s) : 1_min;
  const auto begin = here.net.loop().now();
  bool gave = false, threw = false;
  try {
    gave = co_await io::within(here.net.loop(), patience,
                               [&](io::cancel_token token) { return asks.run(token); });
  } catch (const failure&) {
    threw = true;
  }
  const auto took = here.net.loop().now() - begin;
  state.trial.must(took <= std::min(state.within, patience) + 1_ms, "a batch took {}, within {}",
                   took, state.within);
  ++state.seen.batches;
  state.seen.stopped_batches += static_cast<int>(!gave && !threw);
  int failed = 0;
  for (const asked_thing& each : all) {
    word says = word::kept;
    try {
      if (each.kind == 2)
        state.trial.must(each.count.get() == 1, "one row for thing {}", each.id);
      else
        state.trial.must(each.row.get() == each.id, "thing {} hears of itself", each.id);
    } catch (const failure& thrown) {
      ++failed;
      says = word_of(state, thrown);
    }
    if (each.kind != 0)
      note_told(state, each.id, says);
  }
  state.trial.must(threw ? failed != 0 : !gave || failed == 0, "run() says whether one failed");
  if (failed != 0 && failed != static_cast<int>(all.size()))
    ++state.seen.torn_batches;
}

task<void> commit_all(run_state& state, postgres::transaction& buy,
                      const std::vector<std::int64_t>& ids) {
  word says = word::kept;
  try {
    co_await buy.commit();
  } catch (const failure& thrown) {
    says = word_of(state, thrown);
  }
  if (says != word::nobody_knows)
    for (const std::int64_t id : ids)
      note_told(state, id, says);
}

task<void> buy_some(run_state& state, place& here) {
  std::optional<postgres::transaction> buy;
  try {
    buy.emplace(co_await here.shop.begin());
  } catch (const failure& thrown) {
    (void)word_of(state, thrown);
  }
  if (!buy)
    co_return;
  std::vector<std::int64_t> ids(1 + state.trial.dice().below(3));
  for (std::int64_t& id : ids)
    id = ++state.next;
  const unsigned end = state.one_of(4);
  ++state.seen.ends[end];
  for (std::size_t at = 0; at + 1 < ids.size(); ++at)
    co_await put_one(state, here, *buy, ids[at], false);
  if (state.chance(30))
    (void)co_await here.wait(state.up_to(2_s));
  if (end == 1) {
    co_await vtr::when_all(put_one(state, here, *buy, ids.back(), false),
                           commit_all(state, *buy, ids));
    co_return;
  }
  co_await put_one(state, here, *buy, ids.back(), false);
  if (end == 0) {
    co_await commit_all(state, *buy, ids);
    co_return;
  }
  if (end == 2)
    co_await buy->rollback();
  for (const std::int64_t id : ids)
    note_told(state, id, word::not_kept);
}

task<void> caller(run_state& state, place& here) {
  // Some come together, some one by one, and some when the connections have been idle for long.
  (void)co_await here.wait(state.up_to(state.chance(30) ? 40_s : 5_s));
  const unsigned calls = 1 + state.one_of(4);
  for (unsigned i = 0; i < calls; ++i) {
    switch (state.trial.dice().below(4)) {
    case 0:
      co_await read_one(state, here);
      break;
    case 2:
      co_await ask_a_batch(state, here);
      break;
    case 1: {
      const std::int64_t id = ++state.next;
      co_await put_one(state, here, here.shop, id, true);
      break;
    }
    default:
      co_await buy_some(state, here);
    }
  }
}

// What happens to the whole server.
task<void> fate(run_state& state, place& here) {
  const unsigned blows = state.one_of(4);
  for (unsigned i = 0; i < blows; ++i) {
    (void)co_await here.wait(state.up_to(4_s));
    switch (state.trial.dice().below(4)) {
    case 0:
      here.server.hang_up();
      break;
    case 2:
      here.server.vanish();
      break;
    case 1:
      here.server.forget_statements();
      break;
    default:
      here.server.silent = true;
      (void)co_await here.wait(state.up_to(12_s));
      here.server.silent = false;
      here.server.hang_up(); // it has lost what came meanwhile
    }
  }
}

task<void> evening(run_state& state, place& here, std::size_t connections) {
  const unsigned callers = 1 + state.one_of(30);
  co_await exec::with_scope([&](exec::open_scope& scope) {
    scope.start(fate(state, here));
    for (unsigned i = 0; i < callers; ++i)
      scope.start(caller(state, here));
  });
  state.calm = true;
  (void)co_await here.wait(1_min); // whatever is still on its way comes to its end
  state.trial.must(here.shop.stats().lent == 0, "nothing is lent any more");
  state.trial.must(here.server.open() <= connections, "{} connections are open, of {}",
                   here.server.open(), connections);
  try {
    const auto last = co_await here.shop.one<std::int64_t>(get_thing, std::int64_t{1});
    state.trial.must(last.has_value(), "a last call works");
  } catch (const failure& thrown) {
    state.trial.must(false, "a last call works, and not: {}", thrown.what());
  }
  state.seen.cancels += static_cast<int>(here.server.cancels);
}

void one_run(sim::trial& trial, tally& seen) {
  run_state state{.trial = trial, .seen = seen, .within = trial.between(1_s, 8_s)};
  made_up_database knows;
  teach_things(knows, state);
  settings how{.connections = 1 + static_cast<std::uint32_t>(trial.dice().below(4)),
               .within = state.within,
               .places = 1 + trial.dice().below(5)};
  made_up_network net({.seed = trial.seed(), .in_pieces = trial.dice().below(2) == 0});
  net::run(net, [&](made_up_network& on) -> task<void> {
    return [](made_up_network& at, made_up_database& of, settings with,
              run_state& in) -> task<void> {
      server_type server(at, of);
      server.places = with.places;
      const auto part = [](made_up_network& n, made_up_database& k, server_type& s,
                           const settings& w, run_state& r, exec::open_scope& scope) -> task<void> {
        scope.start(s.serve(scope));
        {
          const std::string address = s.address();
          postgres::database shop(
              n, {.address = address, .connections = w.connections, .within = w.within});
          place here{n, k, s, shop, scope};
          co_await evening(r, here, w.connections);
        }
        scope.cancel();
      };
      co_await exec::with_scope(
          [&](exec::open_scope& scope) { return part(at, of, server, with, in, scope); });
    }(on, knows, how, state);
  });
  for (const auto& [id, says] : state.told) {
    ++seen.words[static_cast<std::size_t>(says)];
    const auto found = state.kept.find(id);
    const int times = found == state.kept.end() ? 0 : found->second;
    trial.must(times <= 1, "thing {} is there once, not {} times", id, times);
    if (says == word::kept)
      trial.must(times == 1, "thing {} was told as kept", id);
    if (says == word::not_kept)
      trial.must(times == 0, "thing {} was told as not kept", id);
  }
}

} // namespace

TEST_CASE("postgres: what each of many callers is told is what the server has kept") {
  tally seen;
  CHECK(sim::search(300, [&seen](sim::trial& trial) { one_run(trial, seen); }));
  // Each kind of end was there, and not once.
  for (const int each : seen.words)
    CHECK(each > 100);
  for (const int each : seen.ends)
    CHECK(each > 100);
  CHECK(seen.reads > 100);
  CHECK(seen.stopped > 100);
  CHECK(seen.cancels > 10);
  CHECK(seen.batches > 300);
  CHECK(seen.stopped_batches > 30);
  CHECK(seen.torn_batches > 100);
  for (const error each : {error::maybe_done, error::connection_lost, error::timed_out,
                           error::already_exists, error::serialization, error::transaction_failed})
    CHECK(seen.errors[static_cast<std::size_t>(each)] > 10);
}
