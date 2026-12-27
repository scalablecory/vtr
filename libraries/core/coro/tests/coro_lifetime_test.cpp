// When what an await takes goes: the order in which a task's locals, parameters and frame are
// released, what it needs of the ABI, and a task destroyed while it waits for one that was
// made outside of it, in whose frame nothing goes on. The frames whose end is watched lie in
// memory of the test's own, which stays, with something in it that says when a coroutine is
// resumed there.
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

namespace {

int resumed_after_free = 0;
int live_frames = 0;

// Memory for one frame each time, used once. What it gets back it fills with a frame that
// counts when it is resumed, whose two functions are its first two words (async_frame.hpp),
// and `written_after_free` says whether anything wrote to one since.
struct watched_frames {
  using functions = std::array<void (*)(void*), 2>;
  struct place {
    alignas(64) std::array<std::byte, 1024> bytes;
    bool used = false;
    bool freed = false;
  };
  std::array<place, 4> places{};

  static functions counting() noexcept {
    void (*const count)(void*) = [](void*) { ++resumed_after_free; };
    return {count, count};
  }
  [[nodiscard]] bool written_after_free() const noexcept {
    const functions expected = counting();
    for (const place& p : places) {
      if (!p.freed)
        continue;
      if (std::memcmp(p.bytes.data(), expected.data(), sizeof expected) != 0)
        return true;
      for (std::size_t i = sizeof expected; i < p.bytes.size(); ++i)
        if (p.bytes[i] != std::byte{0xa5})
          return true;
    }
    return false;
  }

  void* allocate(std::size_t bytes, std::size_t /*alignment*/) noexcept {
    for (place& p : places)
      if (!p.used && bytes <= p.bytes.size()) {
        p.used = true;
        ++live_frames;
        return p.bytes.data();
      }
    return nullptr;
  }
  void deallocate(void* at, std::size_t /*bytes*/, std::size_t /*alignment*/) noexcept {
    --live_frames;
    for (place& p : places)
      if (p.bytes.data() == at) {
        p.freed = true;
        p.bytes.fill(std::byte{0xa5});
        const functions in_it = counting();
        std::memcpy(p.bytes.data(), in_it.data(), sizeof in_it);
      }
  }
};

struct counted {
  int* destroyed;
  explicit counted(int& at) : destroyed(&at) {}
  counted(const counted&) = delete;
  counted& operator=(const counted&) = delete;
  ~counted() { ++*destroyed; }
};

using answer = std::optional<vtr::callback_done<int>>;

// Not inlined, so that an optimizing Clang cannot place their frames in the test's own.
[[gnu::noinline]] vtr::task<int> asks(std::allocator_arg_t, watched_frames&, answer& done,
                                      int& gone) {
  const counted local(gone);
  co_return co_await vtr::callback<int>([&](auto d) { done.emplace(d); });
}
[[gnu::noinline]] vtr::task<void> waits_for(std::allocator_arg_t, watched_frames&,
                                            vtr::task<int>& other, int& result) {
  result = co_await std::move(other);
}
[[gnu::noinline]] vtr::task<void> waits_for_two(std::allocator_arg_t, watched_frames&,
                                                vtr::task<int>& other, vtr::task<int>& another,
                                                int& result) {
  const auto [a, b] = co_await vtr::when_all(std::move(other), std::move(another));
  result = a + b;
}
vtr::task_awaiter<int> as_awaiter(vtr::task<int>& other) {
  return vtr::task_awaiter<int>(std::move(other));
}
[[gnu::noinline]] vtr::task<void> waits_through_an_awaiter(std::allocator_arg_t, watched_frames&,
                                                           vtr::task<int>& other, int& result) {
  result = co_await as_awaiter(other);
}

struct fresh_counts {
  fresh_counts() { resumed_after_free = live_frames = 0; }
};

// Writes its letter to the log when it goes, but for one that was moved from.
class noted {
public:
  noted(std::string& log, char letter) : log_(&log), letter_(letter) {}
  noted(noted&& other) noexcept
      : log_(std::exchange(other.log_, nullptr)), letter_(other.letter_) {}
  noted& operator=(noted&&) = delete;
  ~noted() {
    if (log_ != nullptr)
      *log_ += letter_;
  }

private:
  std::string* log_;
  char letter_;
};

// What a task holds: its parameter `p` and a local of its body `l`.
vtr::task<int> holds(std::string& log, noted /*parameter*/, bool fails) {
  const noted local(log, 'l');
  if (fails)
    throw 1;
  co_return 1;
}
void note(std::string& log, int /*result*/) { log += 'u'; } // the result is used
vtr::task<void> awaits_a_call(std::string& log) {
  note(log, co_await holds(log, noted(log, 'p'), false));
  log += 'n'; // the next statement
}
vtr::task<void> awaits_a_variable(std::string& log) {
  vtr::task<int> work = holds(log, noted(log, 'p'), false);
  note(log, co_await std::move(work));
  log += 'n';
}
vtr::task<void> awaits_a_failure(std::string& log) {
  try {
    note(log, co_await holds(log, noted(log, 'p'), true));
  } catch (int) {
    log += 'c'; // the handler
  }
}
vtr::task<void> awaits_none(std::string& log) {
  {
    const vtr::task<int> work = holds(log, noted(log, 'p'), false);
    log += 'm'; // made
  }
  log += 'n';
  co_return;
}
std::string log_of(vtr::task<void> (*body)(std::string&)) {
  std::string log;
  const vtr::task<void> work = body(log);
  work.handle().resume();
  return log;
}

// Whether a parameter still lives when its call has returned and the full-expression has not
// ended.
struct sets_while_alive {
  bool* alive;
  explicit sets_while_alive(bool& at) : alive(&at) { at = true; }
  sets_while_alive(const sets_while_alive&) = delete;
  sets_while_alive& operator=(const sets_while_alive&) = delete;
  ~sets_while_alive() { *alive = false; }
};
int takes_it(sets_while_alive given) { return *given.alive ? 1 : 0; }
int takes_a_task(vtr::task<int> given) { return given.valid() ? 1 : 0; }

} // namespace

TEST_CASE("coro: a parameter lives as long after its call as the await relies on") {
  int (*const volatile call)(sets_while_alive) = &takes_it;
  bool alive = false;
  const bool outlives = call(sets_while_alive(alive)) == 1 && alive;
  CHECK(!alive);
  CHECK_EQ(outlives, vtr::detail::parameter_outlives_call);
}

// What [[clang::trivial_abi]] on `task` would change, and no other class shows.
TEST_CASE("coro: a task given to a function lives as long after the call as the await relies on") {
  int (*const volatile call)(vtr::task<int>) = &takes_a_task;
  std::string log;
  const bool outlives = call(holds(log, noted(log, 'p'), false)) == 1 && log.empty();
  CHECK_EQ(log, std::string("p"));
  CHECK_EQ(outlives, vtr::detail::parameter_outlives_call);
}

TEST_CASE("coro: a task's locals go before its result is used, its parameters after, and both "
          "before the next statement") {
  CHECK_EQ(log_of(&awaits_a_call), std::string("lupn"));
  CHECK_EQ(log_of(&awaits_a_variable), std::string("lupn"));
}

TEST_CASE("coro: what a task that throws holds is gone before the handler of who awaits it") {
  CHECK_EQ(log_of(&awaits_a_failure), std::string("lpc"));
}

TEST_CASE("coro: the parameters of a task that is never awaited go with the task") {
  CHECK_EQ(log_of(&awaits_none), std::string("mpn"));
}

TEST_CASE("coro: a task destroyed while it waits for one made outside is not gone on with") {
  const fresh_counts fresh;
  watched_frames frames;
  answer done;
  int gone = 0;
  int result = 0;
  {
    vtr::task<int> other = asks(std::allocator_arg, frames, done, gone);
    {
      const vtr::task<void> waiting = waits_for(std::allocator_arg, frames, other, result);
      waiting.handle().resume();
      REQUIRE(done.has_value());
      CHECK(gone == 0);
    }
    CHECK(gone == 1); // the one it waited for went with it
    CHECK(!other.valid());
    (*done)(7); // too late
    CHECK(resumed_after_free == 0);
  }
  CHECK(result == 0);
  CHECK(gone == 1);
  CHECK(live_frames == 0);
  CHECK(!frames.written_after_free());
}

// Safe, since the task uses nothing of what goes: all that it refers to is declared before.
// `co_await std::move(s.run)`, where `s.run` is a coroutine that uses `s`, is not: destroying
// `s` during that await leaves a task that reads an object that is gone.
TEST_CASE("coro: a task that is waited for goes on when the variable it was in is destroyed") {
  const fresh_counts fresh;
  watched_frames frames;
  answer done;
  int gone = 0;
  int result = 0;
  {
    std::optional<vtr::task<int>> other = asks(std::allocator_arg, frames, done, gone);
    const vtr::task<void> waiting = waits_for(std::allocator_arg, frames, *other, result);
    waiting.handle().resume();
    REQUIRE(done.has_value());
    other.reset();
    CHECK(gone == 0);
    (*done)(7);
    CHECK(result == 7);
  }
  CHECK(resumed_after_free == 0);
  CHECK(gone == 1);
  CHECK(live_frames == 0);
  CHECK(!frames.written_after_free());
}

TEST_CASE("coro: a task made outside and waited for to its end gives its result") {
  const fresh_counts fresh;
  watched_frames frames;
  answer done;
  int gone = 0;
  int result = 0;
  {
    vtr::task<int> other = asks(std::allocator_arg, frames, done, gone);
    const vtr::task<void> waiting = waits_for(std::allocator_arg, frames, other, result);
    waiting.handle().resume();
    REQUIRE(done.has_value());
    (*done)(7);
    CHECK(result == 7);
    CHECK(waiting.done());
    CHECK(live_frames == 1); // the other one's is freed once its result is read
  }
  CHECK(resumed_after_free == 0);
  CHECK(gone == 1);
  CHECK(live_frames == 0);
  CHECK(!frames.written_after_free());
}

TEST_CASE("coro: what goes with an assigned task finds the new one, and may assign again") {
  struct at_end {
    vtr::task<int>* variable;
    vtr::task<int>* next;
    bool* found;
    at_end(vtr::task<int>& in, vtr::task<int>& then, bool& saw)
        : variable(&in), next(&then), found(&saw) {}
    at_end(const at_end&) = delete;
    at_end& operator=(const at_end&) = delete;
    ~at_end() {
      *found = variable->valid();
      *variable = std::move(*next);
    }
  };
  const auto held = [](vtr::task<int>& in, vtr::task<int>& then, bool& saw) -> vtr::task<int> {
    const at_end local(in, then, saw);
    co_return co_await vtr::callback<int>([](auto) {});
  };
  const auto gives = [](int number, int& gone) -> vtr::task<int> {
    const counted local(gone);
    co_await vtr::callback<int>([](auto) {});
    co_return number;
  };
  int gone_new = 0, gone_next = 0;
  bool found = false;
  {
    vtr::task<int> next = gives(2, gone_next);
    next.handle().resume();
    vtr::task<int> variable;
    variable = held(variable, next, found);
    variable.handle().resume();
    vtr::task<int> newer = gives(1, gone_new);
    newer.handle().resume();
    variable = std::move(newer);
    CHECK(found);
    CHECK(gone_new == 1); // its place was taken in turn
    CHECK(gone_next == 0);
    CHECK(variable.valid());
    CHECK(!next.valid());
    vtr::task<int>& same = variable;
    variable = std::move(same); // to itself: nothing happens
    CHECK(variable.valid());
    CHECK(gone_next == 0);
  }
  CHECK(gone_next == 1);
}

TEST_CASE("coro: a variable that goes is empty already when a local of its task assigns to it") {
  struct empties {
    vtr::task<int>* variable;
    bool* found;
    empties(vtr::task<int>& in, bool& saw) : variable(&in), found(&saw) {}
    empties(const empties&) = delete;
    empties& operator=(const empties&) = delete;
    ~empties() {
      *found = variable->valid();
      if (*found)
        variable->release(); // the test goes on, and fails below
      *variable = {};
    }
  };
  const auto held = [](std::allocator_arg_t, watched_frames&, vtr::task<int>& in, bool& saw,
                       int& gone) -> vtr::task<int> {
    const counted local(gone);
    const empties last(in, saw);
    co_return co_await vtr::callback<int>([](auto) {});
  };
  const fresh_counts counts;
  watched_frames frames;
  bool found = true;
  int gone = 0;
  {
    vtr::task<int> variable;
    variable = held(std::allocator_arg, frames, variable, found, gone);
    variable.handle().resume();
  }
  CHECK(!found);
  CHECK_EQ(gone, 1);
  CHECK_EQ(live_frames, 0);
}

namespace {
int misplaced = 0; // wides that do not lie at a multiple of 64
struct alignas(64) wide {
  int number;
  int* gone;
  wide(int n, int& count) : number(n), gone(&count) { look(); }
  wide(wide&& other) noexcept : number(other.number), gone(other.gone) { look(); }
  wide& operator=(wide&&) = delete;
  ~wide() { ++*gone; }

private:
  void look() const noexcept {
    // volatile: the compiler takes the alignment for granted
    const volatile auto at = reinterpret_cast<std::uintptr_t>(this);
    misplaced += at % 64 != 0;
  }
};
vtr::task<int> two_later(answer& later) {
  co_return 2 + co_await vtr::callback<int>([&](auto done) { later.emplace(done); });
}
// Waits for a task itself, as only a promise can that lies where the walk finds it.
vtr::task<wide> makes_wide(answer& later, int& gone, bool fails) {
  const int number = co_await two_later(later);
  if (fails)
    throw number;
  co_return wide(number, gone);
}
vtr::task<void> takes_wide(answer& later, int& gone, bool fails, int& got) {
  try {
    const wide it = co_await makes_wide(later, gone, fails);
    got = it.number;
  } catch (int thrown) {
    got = -thrown;
  }
}
} // namespace
TEST_CASE("coro: a result that is aligned to 64 bytes comes back, and goes once") {
  for (const bool fails : {false, true}) {
    answer later;
    int gone = 0;
    int got = 0;
    vtr::task<void> run = takes_wide(later, gone, fails, got);
    CHECK(!run.done());
    run.handle().resume();
    REQUIRE(later.has_value());
    CHECK_EQ(got, 0);
    (*later)(5);
    CHECK(run.done());
    CHECK_EQ(got, fails ? -7 : 7);
    CHECK_EQ(gone, fails ? 0 : 3); // the one returned, the promise's, and the caller's
    CHECK_EQ(misplaced, 0);
  }
  answer never;
  int gone = 0;
  {
    const vtr::task<wide> unused = makes_wide(never, gone, false);
  }
  CHECK_EQ(gone, 0);
}

TEST_CASE("coro: a task destroyed while it waits in a when_all or through a task_awaiter for one "
          "made outside") {
  for (const bool all : {false, true}) {
    const fresh_counts fresh;
    watched_frames frames;
    answer done;
    answer second;
    int gone = 0;
    int result = 0;
    {
      vtr::task<int> other = asks(std::allocator_arg, frames, done, gone);
      vtr::task<int> another = asks(std::allocator_arg, frames, second, gone);
      {
        const vtr::task<void> waiting =
            all ? waits_for_two(std::allocator_arg, frames, other, another, result)
                : waits_through_an_awaiter(std::allocator_arg, frames, other, result);
        waiting.handle().resume();
        REQUIRE(done.has_value());
      }
      (*done)(7);
      if (second)
        (*second)(8);
      CHECK(resumed_after_free == 0);
    }
    CHECK(result == 0);
    CHECK(gone == (all ? 2 : 1)); // one that never ran has made no local
    CHECK(live_frames == 0);
    CHECK(!frames.written_after_free());
  }
}
