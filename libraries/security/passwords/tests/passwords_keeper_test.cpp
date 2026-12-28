// passwords::keeper: what it answers, the line in which tasks wait, what other work of the loop
// sees meanwhile, and what is left when a task is stopped or destroyed.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/within.hpp>
#include <vtr/passwords/keeper.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::argon2_block;
using crypto::argon2_cost;
using crypto::weak_cost;
using passwords::keeper;
using passwords::login_answer;

namespace {

// 2048 blocks and some, so that a run is several slices of the clock below.
constexpr argon2_cost cost{.memory_kib = 1024, .passes = 2};
constexpr weak_cost weak{cost};

// 10 us have passed at each look. A keeper looks once in eight blocks, so a slice of it is 50
// looks and 400 blocks.
struct ticking_clock {
  mutable std::int64_t looks = 0;
  std::int64_t each = 10;
  time::instant now() const noexcept {
    return time::instant{} + time::microseconds(1 + each * looks++);
  }
};

// Another salt at each draw.
struct counting_source {
  std::uint8_t next = 1;
  bool works = true;
  bool fill(std::span<std::byte> out) noexcept {
    for (std::byte& b : out)
      b = std::byte{next++};
    return works;
  }
};

struct place {
  ticking_clock clock;
  exec::executor ex{clock};
  counting_source chance;
  std::vector<argon2_block> memory{std::vector<argon2_block>(cost.blocks())};
  keeper passwords{ex, weak, chance, memory};

  std::string kept(std::string_view typed, const argon2_cost& at = cost) {
    return std::string(crypto::keep_password(typed, weak_cost{at}, chance).view());
  }
  [[nodiscard]] bool wiped() const {
    return std::ranges::all_of(memory, [](const argon2_block& one) {
      return std::ranges::all_of(one.words, [](std::uint64_t word) { return word == 0; });
    });
  }
};

// A task that nobody awaits, for a test that stops or destroys it at a chosen turn.
template <class T>
struct begun {
  std::optional<task<T>> work;
  explicit begun(task<T> t) : work(std::move(t)) { work->handle().resume(); }
  [[nodiscard]] bool ended() const { return work->done(); }
  T result() { return work->handle().promise().take(); }
};

// Turns of the loop until `done`, which must come.
template <class Done>
int turns_until(exec::executor& ex, Done done) {
  int turns = 0;
  while (!done()) {
    REQUIRE(ex.run_ready(1) == 1);
    REQUIRE(++turns < 10'000);
  }
  return turns;
}

char letter(const login_answer& answer) {
  return answer.stopped() ? 's' : !answer ? 'n' : answer.outdated() ? 'o' : 'y';
}

} // namespace

TEST_CASE("passwords: a kept password is right again, and nothing else is") {
  place at;
  const auto line = exec::run(at.ex, at.passwords.keep("correct horse"));
  CHECK(line.view().starts_with("$argon2id$v=19$m=1024,t=2,p=1$AQIDBAUGBwgJCgsMDQ4PEA$"));
  // It is the one that crypto makes of the same salt, so either checks the other's.
  counting_source again;
  CHECK_EQ(crypto::keep_password("correct horse", weak, again).view(), line.view());
  const auto says = [&](std::string_view typed, std::string_view kept) {
    return letter(exec::run(at.ex, at.passwords.check({.typed = typed, .kept = kept})));
  };
  CHECK_EQ(says("correct horse", line), 'y');
  CHECK_EQ(says("correct hors", line), 'n');
  CHECK_EQ(says("correct horse", ""), 'n');
  CHECK_EQ(says("", ""), 'n');
  CHECK_EQ(says("correct horse", at.kept("correct horse", {1024, 1})), 'o');
  CHECK_EQ(says("correct horse", at.kept("correct horse", {64, 32})), 'o');
  CHECK(at.wiped());
  CHECK_EQ(at.passwords.waiting(), 0u);
}

TEST_CASE("passwords: what was typed and kept is read before the task is there") {
  place at;
  std::string typed = "correct horse", kept = at.kept(typed);
  auto check = at.passwords.check({.typed = typed, .kept = kept});
  auto keep = at.passwords.keep(typed);
  std::ranges::fill(typed, 'x');
  std::ranges::fill(kept, 'x');
  CHECK(exec::run(at.ex, std::move(check)));
  const auto line = exec::run(at.ex, std::move(keep));
  CHECK(crypto::check_password({.typed = "correct horse", .kept = line}, weak));
}

TEST_CASE("passwords: one at a time is worked on, and who came first is served first") {
  place at;
  const std::string line = at.kept("words");
  std::string order;
  const auto login = [](place& in, std::string_view typed, std::string_view kept, std::string& said,
                        char name) -> task<void> {
    const auto answer = co_await in.passwords.check({.typed = typed, .kept = kept});
    said += name;
    said += letter(answer);
  };
  exec::task_scope all(at.ex);
  for (char name = 'A'; name < 'F'; ++name)
    all.spawn(login(at, name == 'C' ? "wrong" : "words", name == 'D' ? "" : std::string_view(line),
                    order, name));
  CHECK_EQ(at.passwords.waiting(), 5u);
  const auto end = [](exec::task_scope& of) -> task<void> { co_await of.join(); };
  exec::run(at.ex, end(all));
  CHECK_EQ(order, "AyByCnDnEy");
  CHECK_EQ(at.passwords.waiting(), 0u);
}

TEST_CASE("passwords: with ten logins in the line, another task waits two slices at most") {
  place at;
  const std::string line = at.kept("words");
  // What a drive or a sound does: asks for a time, and notes how late it came.
  struct worst {
    time::duration late{};
    int turns = 0;
    bool over = false;
  } seen;
  const auto beat = [](exec::executor& ex, worst& note) -> task<void> {
    for (time::instant next = ex.now(); !note.over; ++note.turns) {
      next = next + time::milliseconds(1);
      (void)co_await ex.sleep_until(next);
      note.late = std::max(note.late, ex.now() - next);
    }
  };
  const auto login = [](keeper& of, std::string_view kept) -> task<void> {
    CHECK(co_await of.check({.typed = "words", .kept = kept}));
  };
  exec::task_scope logins(at.ex), beats(at.ex);
  beats.spawn(beat(at.ex, seen));
  for (int i = 0; i < 10; ++i)
    logins.spawn(login(at.passwords, line));
  const auto end = [](exec::task_scope& first, exec::task_scope& then, worst& note) -> task<void> {
    co_await first.join();
    note.over = true;
    co_await then.join();
  };
  exec::run(at.ex, end(logins, beats, seen));
  // Ten runs of 2560 us, by the clock of this test, and their wiping: the beat came all along.
  CHECK(seen.turns >= 25);
  // And the loop's own looks, which take as long here as eighty blocks of a run.
  CHECK(seen.late.count_us() <= 2 * keeper::slice.count_us() + 300);
  CHECK(seen.late > keeper::slice); // it did cross a slice
}

TEST_CASE("passwords: under a clock that stands still a run is cut into slices as well") {
  sim::world world(1);
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  counting_source chance;
  constexpr argon2_cost larger{.memory_kib = 8192, .passes = 2};
  keeper passwords(ex, weak_cost{larger}, chance);
  begun one(passwords.check({.typed = "words", .kept = ""}));
  // 16384 blocks to fill and 8196 to wipe, 4096 in a slice.
  const int turns = turns_until(ex, [&] { return one.ended(); });
  CHECK(turns >= 4 + 2);
  CHECK(turns <= 4 + 3);
  CHECK_EQ(letter(one.result()), 'n');
}

TEST_CASE("passwords: who stops waiting in the line leaves it at once, and the others stay") {
  place at;
  const std::string line = at.kept("words");
  io::cancel_source gone;
  begun first(at.passwords.check({.typed = "words", .kept = line}));
  begun second(at.passwords.check({.typed = "words", .kept = line}, gone.token()));
  begun third(at.passwords.keep("other words", gone.token()));
  begun fourth(at.passwords.check({.typed = "word", .kept = line}));
  CHECK_EQ(at.passwords.waiting(), 4u);
  gone.request_cancel();
  // The one at work has its turn, and then they.
  const int turns = turns_until(at.ex, [&] { return second.ended() && third.ended(); });
  CHECK(turns <= 3);
  CHECK(!first.ended());
  CHECK_EQ(at.passwords.waiting(), 2u);
  const auto stopped = second.result();
  CHECK(!stopped);
  CHECK(stopped.stopped());
  CHECK(!stopped.outdated());
  CHECK(!third.result());
  turns_until(at.ex, [&] { return fourth.ended(); });
  CHECK_EQ(letter(first.result()), 'y');
  CHECK_EQ(letter(fourth.result()), 'n');
}

TEST_CASE("passwords: a run that is stopped ends soon, wipes its memory and lets the next begin") {
  place at;
  const std::string line = at.kept("words");
  begun whole(at.passwords.check({.typed = "words", .kept = line}));
  const int all = turns_until(at.ex, [&] { return whole.ended(); });
  // At each turn that a run has.
  for (int turn = 0; turn < all; ++turn) {
    io::cancel_source gone;
    begun one(at.passwords.check({.typed = "words", .kept = line}, gone.token()));
    begun next(at.passwords.check({.typed = "words", .kept = line}));
    for (int i = 0; i < turn; ++i)
      at.ex.run_ready(1);
    REQUIRE(!one.ended());
    gone.request_cancel();
    const int more = turns_until(at.ex, [&] { return one.ended(); });
    CHECK(more <= 5); // to see it, and to wipe
    const char said = letter(one.result());
    // One that had its answer already gives it.
    CHECK(said == 's' || (said == 'y' && turn + more >= all - 1));
    if (turn == 0)
      CHECK_EQ(said, 's');
    turns_until(at.ex, [&] { return next.ended(); });
    CHECK_EQ(letter(next.result()), 'y');
    CHECK(at.wiped());
  }
  // Asked before it began, it takes no turn at work.
  io::cancel_source gone;
  gone.request_cancel();
  begun never(at.passwords.check({.typed = "words", .kept = line}, gone.token()));
  CHECK(never.ended());
  CHECK_EQ(letter(never.result()), 's');
}

TEST_CASE("passwords: a task that is destroyed leaves zeros, and the next one begins") {
  place at;
  const std::string line = at.kept("words");
  for (int turn = 0; turn < 8; ++turn) {
    begun one(at.passwords.check({.typed = "words", .kept = line}));
    begun waits(at.passwords.check({.typed = "words", .kept = line}));
    begun next(at.passwords.check({.typed = "words", .kept = line}));
    for (int i = 0; i < turn; ++i)
      at.ex.run_ready(1);
    REQUIRE(!one.ended());
    CHECK_EQ(at.passwords.waiting(), 3u);
    one.work.reset();
    CHECK(at.wiped());
    waits.work.reset();
    CHECK_EQ(at.passwords.waiting(), 1u);
    turns_until(at.ex, [&] { return next.ended(); });
    CHECK_EQ(letter(next.result()), 'y');
  }
}

TEST_CASE("passwords: an ended task that is still held keeps nothing of the password") {
  place at;
  const std::string line = at.kept("words");
  // The first bytes of a task's frame, which has more than these with every compiler.
  constexpr std::size_t searched = 440;
  // Whether what words can be tried from, the 64 bytes at a start's end, lies there.
  const auto lies_in = [](const auto& ended, const crypto::argon2id_start& start) {
    static_assert(sizeof(start) == 16 + 64);
    const std::string_view secret(reinterpret_cast<const char*>(&start) + 16, 64);
    const std::string_view frame(static_cast<const char*>(ended.work->handle().address()),
                                 searched);
    // Any eight of them in a row.
    for (std::size_t i = 0; i < secret.size(); i += 8)
      if (frame.contains(secret.substr(i, 8)))
        return true;
    return false;
  };
  const crypto::password_checking of_check({.typed = "words", .kept = line}, weak);
  begun check(at.passwords.check({.typed = "words", .kept = line}));
  io::cancel_source gone;
  begun waits(at.passwords.check({.typed = "words", .kept = line}, gone.token()));
  CHECK(lies_in(check, of_check.start())); // at work it has to, and the search finds it
  CHECK(lies_in(waits, of_check.start()));
  gone.request_cancel();
  turns_until(at.ex, [&] { return check.ended() && waits.ended(); });
  CHECK(!lies_in(check, of_check.start()));
  CHECK(!lies_in(waits, of_check.start()));
  counting_source again = at.chance;
  const crypto::password_making of_keep("words", weak, again);
  begun keep(at.passwords.keep("words"));
  CHECK(lies_in(keep, of_keep.start()));
  turns_until(at.ex, [&] { return keep.ended(); });
  CHECK(!lies_in(keep, of_keep.start()));
  CHECK_EQ(letter(check.result()), 'y');
}

TEST_CASE("passwords: a time limit gives no answer that lets somebody in") {
  place at;
  const std::string line = at.kept("words");
  const auto login = [](place& in, std::string_view kept,
                        time::duration limit) -> task<login_answer> {
    co_return co_await io::within(in.ex, limit, [&](auto stop) {
      return in.passwords.check({.typed = "words", .kept = kept}, stop);
    });
  };
  CHECK_EQ(letter(exec::run(at.ex, login(at, line, time::milliseconds(1)))), 's');
  CHECK_EQ(letter(exec::run(at.ex, login(at, line, time::seconds(1)))), 'y');
}

TEST_CASE("passwords: a wrong password for an older line takes as long as a name nobody has") {
  place at;
  const std::string older = at.kept("words", {512, 1}), today = at.kept("words");
  const auto looks = [&](std::string_view typed, std::string_view kept) {
    const auto before = at.clock.looks;
    (void)bool(exec::run(at.ex, at.passwords.check({.typed = typed, .kept = kept})));
    return at.clock.looks - before;
  };
  const auto nobody = looks("wrong", ""), wrong = looks("wrong", today),
             old = looks("wrong", older), right = looks("words", older);
  CHECK_EQ(nobody, wrong);
  // The memory is wiped twice, once for each run, which is a hundredth of the time of a machine.
  const auto wiping = std::int64_t(cost.blocks()) / 8;
  CHECK(old >= nobody - wiping);
  CHECK(old <= nobody + wiping);
  CHECK(right < nobody / 2);
}

TEST_CASE("passwords: a line that needs more memory than the keeper has gets it for its run") {
  place at;
  const std::string larger = at.kept("words", {4096, 1});
  CHECK_EQ(letter(exec::run(at.ex, at.passwords.check({.typed = "words", .kept = larger}))), 'y');
  CHECK_EQ(letter(exec::run(at.ex, at.passwords.check({.typed = "word", .kept = larger}))), 'n');
}

TEST_CASE("passwords: a keeper that goes before its tasks says so") {
  const auto end_it = [](bool with_task) {
    ticking_clock clock;
    exec::executor ex{clock};
    counting_source chance;
    std::optional<keeper> passwords(std::in_place, ex, weak, chance);
    std::optional<begun<login_answer>> one;
    if (with_task)
      one.emplace(passwords->check({.typed = "words", .kept = ""}));
    passwords.reset();
  };
  end_it(false);
  const auto [panicked, text] = testing::panics_with([&] { end_it(true); });
  CHECK(panicked);
  CHECK(text.contains("a passwords::keeper was destroyed before its tasks"));
}

TEST_CASE("passwords: what cannot be done is thrown by the call, and by the constructor") {
  place at;
  const auto thrown = [](auto call) -> char {
    try {
      call();
    } catch (const invalid_argument& e) {
      return e.is(crypto::error::empty_passphrase) ? 'p'
             : e.is(crypto::error::cost_too_low)   ? 'c'
             : e.is(crypto::error::cost_too_high)  ? 'h'
                                                   : '?';
    } catch (const malformed_data& e) {
      return e.is(crypto::error::not_a_kept_password) ? '#'
             : e.is(crypto::error::kept_too_costly)   ? '$'
                                                      : '?';
    } catch (const io_failure& e) {
      return e.is(crypto::error::entropy_failure) ? 'e' : '?';
    } catch (const out_of_space& e) {
      return e.is(errc::no_space) ? 's' : '?';
    }
    return '-';
  };
  CHECK_EQ(thrown([&] { (void)at.passwords.keep(""); }), 'p');
  CHECK_EQ(thrown([&] { (void)at.passwords.check({.typed = "words", .kept = "words"}); }), '#');
  CHECK_EQ(thrown([&] {
             (void)at.passwords.check({.typed = "words",
                                       .kept = "$argon2id$v=19$m=4294967295,t=9,p=1$c29tZXNhbHQ$"
                                               "nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4"});
           }),
           '$');
  at.chance.works = false;
  CHECK_EQ(thrown([&] { (void)at.passwords.keep("words"); }), 'e');
  CHECK_EQ(at.passwords.waiting(), 0u);
  CHECK_EQ(thrown([&] { keeper(at.ex, argon2_cost{64, 3}, at.chance); }), 'c');
  // One whose lines the keeper would refuse, before its memory is asked for: 2 TiB here.
  CHECK_EQ(thrown([&] { keeper(at.ex, argon2_cost{1u << 31, 1}, at.chance); }), 'h');
  CHECK_EQ(thrown([&] { keeper(at.ex, argon2_cost{8 * 1024, 5, 128}, at.chance); }), 'h');
  CHECK_EQ(thrown([&] { keeper(at.ex, weak_cost{{8, 530'000}}, at.chance, at.memory); }), 'h');
  const auto few = std::span(at.memory).first(cost.blocks() - 1);
  CHECK_EQ(thrown([&] { keeper(at.ex, weak, at.chance, few); }), 's');
}
