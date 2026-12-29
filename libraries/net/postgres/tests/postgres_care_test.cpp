// What a program must be able to rely on when calls are given up, frames are destroyed and
// connections are lent on: a write that is kept is never told as one that is not, a request to give
// a statement up hits no other one, and nobody waits for what cannot come (database.hpp).
#include "world.hpp"

#include <array>
#include <coroutine>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/sim/trial.hpp>
#include <vtr/testing/panics.hpp>

namespace {

using namespace world;

// A frame that a test can destroy while it is suspended, as a server does with a request whose
// client has gone.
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
held hold(task<void> what) { co_await std::move(what); }

task<void> buy_and_wait(place& here, time::duration time) {
  auto buy = co_await here.shop.begin();
  (void)co_await buy.execute(take_one, std::int64_t{1});
  (void)co_await here.wait(time);
  co_await buy.commit();
}

} // namespace

// --- what is told of a write ------------------------------------------------------------------

TEST_CASE("postgres: a write whose rows find no room in the arena is told as kept") {
  run([](place& here) -> task<void> {
    std::array<std::byte, 4> room;
    alloc::arena small(room);
    CHECK(co_await error_of(here.shop.all<std::int64_t>(small, add_order, std::int64_t{1})) ==
          error::kept_unread);
    CHECK(co_await error_of(here.shop.all<std::int64_t>(small, count_products)) ==
          error::no_memory);
    // In a transaction it is not kept yet, and will not be.
    auto buy = co_await here.shop.begin();
    CHECK(co_await error_of(buy.all<std::int64_t>(small, add_order, std::int64_t{2})) ==
          error::no_memory);
    CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
    CHECK_EQ(times(here, "commit"), 0u);
    // With its commit on the way it is.
    auto quick = co_await here.shop.begin();
    outcome placed, kept;
    co_await vtr::when_all(note(placed, quick.all<std::int64_t>(small, add_order, std::int64_t{3})),
                           note(kept, quick.commit()));
    CHECK(placed.failure == error::kept_unread);
    CHECK(!kept.failure);
  });
}

TEST_CASE("postgres: a procedure that fails outside of a transaction may have kept a part") {
  run([](place& here) -> task<void> {
    static constexpr char call[] = "call close_the_day($1)";
    here.knows.on(call, {}, [](const given_values& values) {
      return values.whole(0) == 0 ? reply::refuse("P0001", "the till does not fit")
                                  : reply::done("CALL");
    });
    CHECK(co_await error_of(here.shop.execute(call, std::int64_t{0})) == error::maybe_done);
    CHECK(co_await error_of(here.shop.execute(call, std::int64_t{1})) == std::nullopt);
    // Inside of one it cannot.
    auto day = co_await here.shop.begin();
    CHECK(co_await error_of(day.execute(call, std::int64_t{0})) == error::refused);
  });
}

// --- statements that are given up -------------------------------------------------------------

TEST_CASE("postgres: giving a statement up does not hit the transaction behind it") {
  // The commit that nobody waits for ends at about the time at which its cancel request comes, and
  // the next transaction, which has the connection already, begins then.
  for (int late = 0; late <= 200; late += 25) {
    made_up_database knows;
    knows.on("commit", {}, [late, first = true](const given_values&) mutable {
      reply made;
      if (std::exchange(first, false))
        made.takes = 3_s + time::microseconds(late);
      return made;
    });
    run(
        [](place& here) -> task<void> {
          auto buy = co_await here.shop.begin();
          (void)co_await buy.execute(take_one, std::int64_t{1});
          outcome first, second, commit;
          const auto next = [](place& at, outcome& says, outcome& ends) -> task<void> {
            const auto start = at.net.loop().now();
            auto other = co_await at.shop.begin(); // when nobody waits for the commit any more
            // Until the request has begun its way, which takes three times 50 us.
            (void)co_await at.wait(start + 3_s + 20_us - at.net.loop().now());
            co_await note(says, other.execute(slow_write, std::int64_t{1}));
            co_await note(ends, other.commit());
          };
          co_await vtr::when_all(note(first, buy.commit()), next(here, second, commit));
          CHECK(first.failure == error::maybe_done);
          CHECK_EQ(here.server.cancels, 1u);
          CHECK(second.over && !second.failure);
          CHECK(commit.over && !commit.failure);
        },
        {.connections = 1, .within = 2_s}, knows);
  }
}

TEST_CASE("postgres: behind a request to give up that nobody answered the connection is closed") {
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.one<std::int64_t>(count_products);
        io::cancel_source stop;
        bool gave = true;
        co_await vtr::when_all(
            note_stopped(gave, here.shop.one<product>(slow_read, std::int64_t{3}, stop.token())),
            stop_after(here, 500_ms, stop));
        // The request is heard at 1.5 s, and acted on long after it is given up.
        here.server.cancels_take = 9_s;
        (void)co_await here.wait(7_s);
        CHECK_EQ(here.server.cancels, 1u);
        const auto changed = co_await here.shop.execute(slow_write, std::int64_t{5});
        CHECK_EQ(changed, 1u);
        CHECK_EQ(here.server.connections, 2u);
      },
      {.connections = 1});
}

TEST_CASE("postgres: while a request to give up is on its way, others get another connection") {
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    here.server.cancels_take = 4_s;
    io::cancel_source stop;
    bool gave = true;
    co_await vtr::when_all(
        note_stopped(gave, here.shop.one<product>(slow_read, std::int64_t{3}, stop.token())),
        stop_after(here, 500_ms, stop));
    // The statement is over by itself at 3 s, and the request at 5.5 s.
    (void)co_await here.wait(3_s);
    const auto begin = here.net.loop().now();
    const auto changed = co_await here.shop.execute(take_one, std::int64_t{1});
    CHECK_EQ(changed, 1u);
    CHECK(here.net.loop().now() - begin < 1_s);
    CHECK_EQ(here.server.connections, 2u);
  });
}

TEST_CASE("postgres: a statement whose caller left behind one that is wanted keeps nobody away") {
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.one<std::int64_t>(count_products);
        outcome wanted, later;
        io::cancel_source stop;
        bool gave = true;
        const auto asks_later = [](place& at, outcome& says) -> task<void> {
          (void)co_await at.wait(3_s);
          co_await note(says, at.shop.one<std::int64_t>(count_products));
        };
        co_await vtr::when_all(
            note(wanted, here.shop.one<product>(slow_read, std::int64_t{5})),
            note_stopped(gave, here.shop.one<std::int64_t>(count_products, stop.token())),
            stop_after(here, 500_ms, stop), asks_later(here, later));
        CHECK(wanted.over && !wanted.failure);
        CHECK(!gave);
        CHECK(later.over && !later.failure);
        CHECK_EQ(here.server.cancels, 0u);
        CHECK_EQ(here.shop.stats().waited, 1u); // the first of all, for the connection
        CHECK_EQ(here.shop.stats().behind, 2u); // both that came while the slow one ran
        (void)co_await here.shop.one<std::int64_t>(count_products);
        CHECK_EQ(here.shop.stats().behind, 2u); // that one had the connection for itself
      },
      {.connections = 1});
}

TEST_CASE("postgres: a statement that runs on although nobody wants it loses its connection") {
  run(
      [](place& here) -> task<void> {
        here.server.ignores_cancels = true;
        CHECK(co_await error_of(here.shop.execute(slow_write, std::int64_t{1000})) ==
              error::maybe_done);
        (void)co_await here.wait(4_s);
        CHECK_EQ(here.server.cancels, 1u);
        CHECK_EQ(here.shop.stats().connections, 0u);
        const auto count = co_await here.shop.one<std::int64_t>(count_products);
        CHECK_EQ(*count, 3);
      },
      {.connections = 1, .within = 2_s});
}

TEST_CASE("postgres: rollback() gives up the statement in front of it") {
  run([](place& here) -> task<void> {
    auto buy = co_await here.shop.begin();
    io::cancel_source stop;
    bool gave = true;
    const auto begin = here.net.loop().now();
    co_await vtr::when_all(
        note_stopped(gave, buy.execute(slow_write, std::int64_t{1000}, stop.token())),
        stop_after(here, 1_s, stop));
    co_await buy.rollback();
    CHECK(!gave);
    CHECK(here.net.loop().now() - begin < 2_s);
    CHECK_EQ(here.server.cancels, 1u);
    CHECK_EQ(times(here, "rollback"), 1u);
    CHECK_EQ(here.shop.stats().lent, 0u);
    // Its connection is as good as before, and so is the one that is never lent.
    CHECK(co_await error_of(buy_and_wait(here, 0_s)) == std::nullopt);
    CHECK_EQ(here.shop.stats().connections, 2u);
    CHECK_EQ(here.server.connections, 2u);
  });
}

// --- the end of a transaction -----------------------------------------------------------------

TEST_CASE("postgres: rollback() behind a commit() that failed does nothing") {
  made_up_database knows;
  knows.on("commit", {}, [](const given_values&) {
    return reply::refuse("40001", "could not serialize access");
  });
  run(
      [](place& here) -> task<void> {
        auto failed = co_await here.shop.begin();
        CHECK(co_await error_of(failed.execute(take_one, std::int64_t{-1})) == error::check_failed);
        CHECK(co_await error_of(failed.commit()) == error::transaction_failed);
        co_await failed.rollback();
        auto refused = co_await here.shop.begin();
        (void)co_await refused.execute(take_one, std::int64_t{1});
        CHECK(co_await error_of(refused.commit()) == error::serialization);
        co_await refused.rollback();
        CHECK_EQ(times(here, "rollback"), 1u); // that of the first commit()
        CHECK_EQ(here.shop.stats().lent, 0u);
      },
      {}, knows);
}

TEST_CASE("postgres: rollback() behind a commit() that kept everything ends the program") {
  const auto [panicked, text] = testing::panics_with([] {
    run([](place& here) -> task<void> {
      auto buy = co_await here.shop.begin();
      (void)co_await buy.execute(take_one, std::int64_t{1});
      co_await buy.commit();
      co_await buy.rollback();
    });
  });
  CHECK(panicked);
  CHECK(text.find("used after its commit()") != std::string::npos);
}

TEST_CASE("postgres: a commit that an exception takes along before it was awaited is no mistake") {
  run([](place& here) -> task<void> {
    auto buy = co_await here.shop.begin();
    (void)co_await buy.execute(take_one, std::int64_t{1});
    const auto fails = [](postgres::transaction& of) -> task<void> {
      const auto later = of.commit();
      raise<state_conflict>(errc::closed);
      co_return;
    };
    bool failed = false;
    try {
      co_await fails(buy);
    } catch (const state_conflict&) {
      failed = true;
    }
    CHECK(failed);
    co_await buy.rollback();
    CHECK_EQ(times(here, "commit"), 0u);
  });
}

TEST_CASE("postgres: what becomes of one transaction is not taken for the next one's") {
  run(
      [](place& here) -> task<void> {
        // The second one has the connection as soon as the first has sent its commit.
        const auto next = [](place& at, outcome& out) -> task<void> {
          auto other = co_await at.shop.begin();
          (void)co_await at.wait(3_s);
          (void)co_await other.execute(take_one, std::int64_t{1});
          co_await note(out, other.commit());
        };
        for (const bool refused : {true, false}) {
          auto buy = co_await here.shop.begin();
          io::cancel_source stop;
          outcome first, kept, second;
          const auto says = [](outcome& out, postgres::transaction& of, bool wrong,
                               io::cancel_token token) -> task<void> {
            if (wrong)
              co_await note(out, of.execute(take_one, std::int64_t{-1}));
            else
              co_await note(out, of.execute(slow_write, std::int64_t{2}, token));
          };
          co_await vtr::when_all(says(first, buy, refused, stop.token()), note(kept, buy.commit()),
                                 next(here, second), stop_after(here, 1_s, stop));
          CHECK_EQ(first.failure.has_value(), refused);
          CHECK_EQ(kept.failure.has_value(), refused);
          CHECK(second.over && !second.failure);
        }
      },
      {.connections = 1});
}

// --- who waits --------------------------------------------------------------------------------

TEST_CASE("postgres: a transaction that is given to a frame which goes is given to the next") {
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin();
        (void)co_await buy.execute(take_one, std::int64_t{1});
        held waits = hold(buy_and_wait(here, 0_s));
        const auto commits = [](postgres::transaction& of) -> task<void> { co_await of.commit(); };
        held commit = hold(commits(buy)); // which gives the connection on, at once
        CHECK(!waits.done());
        waits.destroy();
        (void)co_await here.wait(1_s);
        CHECK(commit.done());
        CHECK_EQ(here.shop.stats().lent, 0u);
        CHECK(co_await error_of(buy_and_wait(here, 0_s)) == std::nullopt);
      },
      {.connections = 1, .within = 5_s});
}

TEST_CASE("postgres: a database that goes before a call has heard its answer ends the program") {
  const auto [panicked, text] = testing::panics_with([] {
    run(
        [](place& here) -> task<void> {
          const std::string address = here.server.address();
          std::optional<postgres::database> shop;
          shop.emplace(here.net, postgres::database_config{.address = address});
          // Both are woken by the same refusal, and the first one takes the database along.
          const auto asks = [](std::optional<postgres::database>& it, bool ends) -> task<void> {
            (void)co_await error_of(it->one<std::int64_t>(count_products));
            if (ends)
              it.reset();
          };
          co_await vtr::when_all(asks(shop, true), asks(shop, false));
        },
        {.places = 0});
  });
  CHECK(panicked);
  CHECK(text.find("a call still waits for an answer while its database is destroyed") !=
        std::string::npos);
}

TEST_CASE("postgres: who waits is not forgotten when the server has room again") {
  run(
      [](place& here) -> task<void> {
        outcome read;
        const auto asks = [](place& at, outcome& out) -> task<void> {
          (void)co_await at.wait(100_ms);
          const auto begin = at.net.loop().now();
          co_await note(out, at.shop.one<std::int64_t>(count_products));
          CHECK(at.net.loop().now() - begin < 4_s);
        };
        const auto frees = [](place& at) -> task<void> {
          (void)co_await at.wait(2_s);
          at.server.places = 100;
        };
        co_await vtr::when_all(buy_and_wait(here, 20_s), asks(here, read), frees(here));
        CHECK(read.over && !read.failure);
      },
      {.places = 1});
}

TEST_CASE("postgres: of two busy connections the one whose statement has just begun is taken") {
  run(
      [](place& here) -> task<void> {
        outcome old, young, third;
        const auto later = [](place& at, outcome& out, time::duration time,
                              std::int64_t takes) -> task<void> {
          (void)co_await at.wait(time);
          const auto begin = at.net.loop().now();
          co_await note(out, at.shop.one<product>(slow_read, takes));
          CHECK(at.net.loop().now() - begin < 4_s + time::seconds(takes));
        };
        co_await vtr::when_all(note(old, here.shop.one<product>(slow_read, std::int64_t{10})),
                               later(here, young, 1_s, 3), later(here, third, 2_s, 0));
        CHECK(old.over && young.over && third.over);
        CHECK_EQ(here.server.connections, 2u);
      },
      {.connections = 2});
}

// --- idle connections ------------------------------------------------------------------------

TEST_CASE("postgres: a connection that nobody uses is closed after five minutes") {
  run([](place& here) -> task<void> {
    co_await vtr::when_all(buy_and_wait(here, 1_s), buy_and_wait(here, 1_s));
    CHECK_EQ(here.shop.stats().connections, 3u);
    // One is used now and then, and stays.
    for (int minute = 0; minute < 6; ++minute) {
      (void)co_await here.shop.one<std::int64_t>(count_products);
      (void)co_await here.wait(1_min);
    }
    CHECK_EQ(here.shop.stats().connections, 1u);
    CHECK_EQ(here.server.open(), 1u);
    (void)co_await here.wait(5_min);
    CHECK_EQ(here.server.open(), 0u);
    const auto count = co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(*count, 3);
  });
}

TEST_CASE("postgres: a transaction that rests for long keeps its connection") {
  run([](place& here) -> task<void> {
    CHECK(co_await error_of(buy_and_wait(here, 20_min)) == std::nullopt);
    CHECK_EQ(times(here, "commit"), 1u);
  });
}

TEST_CASE("postgres: a database can go while it works on the rounds of its password") {
  made_up_database knows;
  knows.password = "open sesame";
  knows.rounds = 200'000;
  run(
      [](place& here) -> task<void> {
        {
          const std::string address = here.server.address();
          postgres::database shop(here.net, {.address = address, .password = "open sesame"});
          io::cancel_source stop;
          bool gave = true;
          const auto stops = [](place& at, io::cancel_source& out) -> task<void> {
            // The client has what it needs for the rounds one way after its second message.
            while (at.server.writes < 2)
              (void)co_await at.wait(1_us);
            (void)co_await at.wait(50_us); // as made_up_network.cpp has it for one machine
            for (int turn = 0; turn < 50; ++turn)
              co_await at.net.loop().yield();
            out.request_cancel();
          };
          co_await vtr::when_all(
              note_stopped(gave, shop.one<std::int64_t>(count_products, stop.token())),
              stops(here, stop));
          CHECK(!gave);
          CHECK_EQ(here.server.open(), 1u);
        }
        (void)co_await here.wait(1_ms);
        CHECK_EQ(here.server.open(), 0u);
      },
      {}, knows);
}

// --- large answers ----------------------------------------------------------------------------

namespace {
constexpr char large_rows[] = "select id, name from products where large = $1";
std::string name_of(std::int64_t id) {
  // Some are larger than a block, some much smaller.
  const std::size_t size = id % 4 == 3 ? static_cast<std::size_t>(16'000 + id * 7919 % 8'000)
                                       : static_cast<std::size_t>(id * 37 % 900);
  return std::string(size, static_cast<char>('a' + id % 26));
}
bool as_sent(const postgres::rows<product>& all, std::int64_t from, std::size_t count) {
  std::int64_t id = from;
  for (const product& each : all) {
    if (each.id != id || each.name != name_of(id))
      return false;
    ++id;
  }
  return all.size() == count;
}
} // namespace

TEST_CASE("postgres: answers over many blocks stay whole, in whatever pieces they come") {
  for (unsigned seed = 1; seed <= 6; ++seed) {
    made_up_database knows;
    teach(knows);
    knows.on(large_rows, {{"id", 20}, {"name", 25}}, [](const given_values& values) {
      std::vector<reply::row> rows;
      for (std::int64_t id = values.whole(0); id < values.whole(0) + 12; ++id)
        rows.push_back({whole_number(id), name_of(id)});
      return reply::of(std::move(rows));
    });
    made_up_network net({.seed = seed, .in_pieces = true});
    const act part = [](place& here) -> task<void> {
      std::vector<std::pair<std::int64_t, postgres::rows<product>>> kept;
      const auto asks = [](place& at, std::int64_t from, auto& into) -> task<void> {
        auto rows = co_await at.shop.all<product>(large_rows, from);
        CHECK(as_sent(rows, from, 12));
        into.emplace_back(from, std::move(rows));
      };
      for (std::int64_t round = 0; round < 3; ++round) {
        co_await vtr::when_all(asks(here, round * 100, kept), asks(here, round * 100 + 41, kept));
        if (kept.size() > 2) // the memory of some is used again while others are held
          kept.erase(kept.begin(), kept.begin() + 2);
        for (const auto& [from, rows] : kept)
          CHECK(as_sent(rows, from, 12));
      }
    };
    net::run(net, [&](made_up_network& on) { return stage(on, knows, {.connections = 1}, part); });
  }
}

// --- frames that go at any time ---------------------------------------------------------------

namespace {

constexpr char put_thing[] = "insert into things (id) values ($1)";

// What the server keeps.
struct store {
  std::map<std::uint32_t, std::vector<std::int64_t>> open = {}; // by connection
  std::map<std::int64_t, int> kept = {};                        // how often
};
void teach_store(made_up_database& knows, store& in) {
  knows.on(put_thing, {}, [&in](const given_values& values) {
    auto made = reply::done("INSERT 0 1");
    made.takes = 20_ms;
    made.does = [&in, id = values.whole(0), on = values.connection](char status) {
      if (status == 'I')
        ++in.kept[id];
      else
        in.open[on].push_back(id);
    };
    return made;
  });
  knows.on("commit", {}, [&in](const given_values& values) {
    reply made;
    made.takes = 30_ms;
    made.does = [&in, on = values.connection](char status) {
      if (status == 'T')
        for (const std::int64_t id : in.open[on])
          ++in.kept[id];
      in.open.erase(on);
    };
    return made;
  });
  knows.on("rollback", {}, [&in](const given_values& values) {
    reply made;
    made.does = [&in, on = values.connection](char) { in.open.erase(on); };
    return made;
  });
}

enum class deed : std::uint8_t { read, write, together, apart, undone, dropped };
task<void> do_it(place& here, deed what, std::int64_t id) {
  try {
    if (what == deed::read) {
      (void)co_await here.shop.one<product>(slow_read, std::int64_t{1});
      co_return;
    }
    if (what == deed::write) {
      (void)co_await here.shop.execute(put_thing, id);
      co_return;
    }
    auto buy = co_await here.shop.begin();
    (void)co_await buy.execute(put_thing, id);
    if (what == deed::together) {
      co_await vtr::when_all(buy.execute(put_thing, id + 1), buy.commit());
      co_return;
    }
    (void)co_await buy.execute(put_thing, id + 1);
    if (what == deed::apart)
      co_await buy.commit();
    if (what == deed::undone)
      co_await buy.rollback();
  } catch (const failure&) { // what is kept is looked at, not what is told
  }
}

struct running {
  time::instant until;
  held frame;
};
task<void> crowd(sim::trial& trial, place& here, std::map<std::int64_t, deed>& did, int& cut) {
  std::vector<running> all;
  const auto end_some = [&](bool every) {
    std::erase_if(all, [&](running& one) {
      if (!every && here.net.loop().now() < one.until)
        return false;
      cut += one.frame.done() ? 0 : 1;
      one.frame.destroy();
      return true;
    });
  };
  for (std::int64_t id = 2; id <= 80; id += 2) {
    const auto what = static_cast<deed>(trial.dice().below(6));
    did[id] = what;
    // Half of them go while something of theirs is under way.
    const auto most = trial.dice().below(2) == 0 ? 100_ms : 2_s;
    all.push_back({here.net.loop().now() + trial.between(0_s, most), hold(do_it(here, what, id))});
    if (trial.dice().below(3) == 0)
      (void)co_await here.wait(trial.between(0_s, 200_ms));
    end_some(false);
    if (trial.dice().below(25) == 0)
      here.server.hang_up();
  }
  while (!all.empty()) {
    (void)co_await here.wait(5_ms);
    end_some(false);
  }
  (void)co_await here.wait(1_min);
}

} // namespace

TEST_CASE("postgres: frames that are destroyed at any time leave nothing half done or lent") {
  int cut = 0;
  CHECK(sim::search(100, [&cut](sim::trial& trial) {
    store keeps;
    made_up_database knows;
    teach(knows);
    teach_store(knows, keeps);
    std::map<std::int64_t, deed> did;
    const settings how{.connections = 1 + static_cast<std::uint32_t>(trial.dice().below(4)),
                       .within = trial.between(1_s, 6_s)};
    made_up_network net({.seed = trial.seed()});
    net::run(net, [&](made_up_network& on) -> task<void> {
      return [](made_up_network& at, made_up_database& of, settings with, sim::trial& in,
                std::map<std::int64_t, deed>& what, int& ended) -> task<void> {
        server_type server(at, of);
        co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> {
          return
              [](made_up_network& n, made_up_database& k, server_type& s, settings w, sim::trial& t,
                 std::map<std::int64_t, deed>& d, int& e, exec::open_scope& open) -> task<void> {
                open.start(s.serve(open));
                {
                  const std::string address = s.address();
                  postgres::database shop(
                      n, {.address = address, .connections = w.connections, .within = w.within});
                  place here{n, k, s, shop, open};
                  co_await crowd(t, here, d, e);
                  t.must(shop.stats().lent == 0, "nothing is lent any more");
                  const auto last = co_await error_of(shop.one<std::int64_t>(count_products));
                  t.must(!last, "a last call works");
                }
                open.cancel();
              }(at, of, server, with, in, what, ended, scope);
        });
      }(on, knows, how, trial, did, cut);
    });
    for (const auto& [id, what] : did) {
      const int first = keeps.kept[id], second = keeps.kept[id + 1];
      trial.must(first <= 1 && second <= 1, "thing {} is there once", id);
      if (what == deed::together || what == deed::apart)
        trial.must(first == second, "both things of {} are kept, or none", id);
      if (what == deed::undone || what == deed::dropped)
        trial.must(first + second == 0, "nothing of {} is kept", id);
    }
  }));
  CHECK_EQ(cut > 500 ? 500 : cut, 500);
}
