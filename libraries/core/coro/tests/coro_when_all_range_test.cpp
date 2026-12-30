// vtr::when_all of a vector of tasks, and of a span: the results in the order of the tasks, the
// first failure, and every frame and result when it goes early.
#include <algorithm>
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all_range.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using frames_type = vtr::testing::counting_frames;

struct event {
  std::coroutine_handle<> waiter;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
  void fire() { std::exchange(waiter, {}).resume(); }
};

// A result that can only be moved, and counts those that live.
struct parcel {
  int weight;
  int* live;
  parcel(int w, int& count) : weight(w), live(&count) { ++count; }
  parcel(parcel&& from) noexcept : weight(from.weight), live(from.live) { ++*live; }
  parcel& operator=(parcel&&) = delete;
  ~parcel() { --*live; }
};

vtr::task<parcel> pack(std::allocator_arg_t, frames_type&, event& on, int weight, int& live) {
  co_await on;
  if (weight < 0)
    throw std::runtime_error(std::to_string(weight));
  co_return parcel(weight, live);
}

struct outcome {
  std::vector<int> weights;
  std::string thrown;
  bool resumed = false;
};
// One parcel for each weight, each when its event comes; a weight below 0 is a failure.
vtr::task<void> pack_all(std::allocator_arg_t, frames_type& frames, std::vector<event>& on,
                         const std::vector<int>& weights, int& live, outcome& out) {
  try {
    std::vector<vtr::task<parcel>> packing;
    for (std::size_t i = 0; i < weights.size(); ++i)
      packing.push_back(pack(std::allocator_arg, frames, on[i], weights[i], live));
    const std::vector<parcel> all =
        co_await vtr::when_all(std::allocator_arg, frames, std::move(packing));
    for (const parcel& each : all)
      out.weights.push_back(each.weight);
  } catch (const std::runtime_error& e) {
    out.thrown = e.what();
  } catch (const vtr::out_of_space&) {
    out.thrown = "out of space";
  }
  out.resumed = true;
}
} // namespace

TEST_CASE("coro: when_all of a vector gives the results in its order, whoever ends first") {
  const std::vector<int> weights{7, 5, 3, 9};
  std::vector<std::size_t> order{0, 1, 2, 3};
  do {
    frames_type frames;
    std::vector<event> on(4);
    int live = 0;
    outcome out;
    vtr::start_detached(pack_all(std::allocator_arg, frames, on, weights, live, out));
    for (const std::size_t i : order) {
      CHECK(!out.resumed);
      on[i].fire();
    }
    CHECK(out.resumed);
    CHECK(out.weights == weights);
    CHECK_EQ(live, 0);
    CHECK_EQ(frames.in_use(), 0u);
    CHECK_EQ(frames.allocations, 9u); // the parent's, each task's, and one around each
  } while (std::ranges::next_permutation(order).found);
}

TEST_CASE("coro: when_all of a vector rethrows the first failure when all have ended, and the "
          "results go") {
  frames_type frames;
  std::vector<event> on(4);
  int live = 0;
  outcome out;
  vtr::start_detached(pack_all(std::allocator_arg, frames, on, {7, -1, 3, -2}, live, out));
  for (const std::size_t i : {3u, 1u, 0u}) {
    on[i].fire();
    CHECK(!out.resumed);
  }
  on[2].fire();
  CHECK(out.resumed);
  CHECK_EQ(out.thrown, std::string("-2")); // the last in the row, and the first to fail
  CHECK_EQ(live, 0);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("coro: destroying a coroutine that waits for a vector destroys the results that are "
          "there and the tasks that still run") {
  const std::vector<int> weights{7, 5, 3};
  for (unsigned fired = 0; fired < 7; ++fired) {
    frames_type frames;
    std::vector<event> on(3);
    int live = 0;
    outcome out;
    const auto waiting =
        vtr::make_detached(pack_all(std::allocator_arg, frames, on, weights, live, out));
    waiting.resume();
    int ended = 0;
    for (unsigned i = 0; i < 3; ++i)
      if (fired >> i & 1) {
        on[i].fire();
        ++ended;
      }
    CHECK_EQ(live, ended);
    waiting.destroy();
    CHECK_EQ(live, 0);
    CHECK(!out.resumed);
    CHECK_EQ(frames.in_use(), 0u);
  }
}

TEST_CASE("coro: a when_all of a vector that is refused a frame throws, and has run no task") {
  // In order: the parent's own; each task's; the one around each.
  for (std::size_t given = 1; given <= 6; ++given) {
    frames_type frames;
    std::vector<event> on(3);
    int live = 0;
    outcome out;
    frames.refuse_after = given;
    frames.refusals = 1;
    vtr::start_detached(pack_all(std::allocator_arg, frames, on, {1, 2, 3}, live, out));
    CHECK_EQ(frames.refused, 1u);
    CHECK_EQ(out.thrown, std::string("out of space"));
    for (const event& e : on)
      CHECK(!e.waiter);
    CHECK_EQ(frames.in_use(), 0u);
  }
}

namespace {
vtr::task<int> at_once(int n) { co_return n; }
vtr::task<int> later(event& on, int n) {
  co_await on;
  co_return n;
}
vtr::task<void> add(std::vector<vtr::task<int>> numbers, int& sum) {
  const std::vector<int> all = co_await vtr::when_all(std::move(numbers));
  sum = std::accumulate(all.begin(), all.end(), 1);
}
} // namespace

TEST_CASE("coro: when_all of a vector goes on at once when no task waits, or there is none") {
  int sum = 0;
  vtr::start_detached(add({}, sum));
  CHECK_EQ(sum, 1);

  std::vector<vtr::task<int>> numbers;
  for (int i = 0; i < 1000; ++i)
    numbers.push_back(at_once(i));
  vtr::start_detached(add(std::move(numbers), sum));
  CHECK_EQ(sum, 499501);

  // The last of them waits, or the first.
  for (const int waits : {0, 9}) {
    event on;
    sum = 0;
    std::vector<vtr::task<int>> ten;
    for (int i = 0; i < 10; ++i)
      ten.push_back(i == waits ? later(on, i) : at_once(i));
    vtr::start_detached(add(std::move(ten), sum));
    CHECK_EQ(sum, 0);
    on.fire();
    CHECK_EQ(sum, 46);
  }
}

namespace {
vtr::task<void> walk(event& on, int& steps) {
  co_await on;
  ++steps;
}
vtr::task<void> walk_all(std::vector<event>& on, int& steps, bool& done) {
  std::vector<vtr::task<void>> walks;
  for (event& each : on)
    walks.push_back(walk(each, steps));
  static_assert(std::is_void_v<decltype(vtr::when_all(std::move(walks)).await_resume())>);
  co_await vtr::when_all(std::move(walks));
  done = true;
}
} // namespace

TEST_CASE("coro: when_all of a vector of tasks without results waits for all of them") {
  std::vector<event> on(5);
  int steps = 0;
  bool done = false;
  vtr::start_detached(walk_all(on, steps, done));
  for (std::size_t i = 5; i-- > 0;) {
    CHECK(!done);
    on[i].fire();
  }
  CHECK(done);
  CHECK_EQ(steps, 5);
}

namespace {
// Fires its event when it goes: a task that ends another on its way out.
struct last_word {
  event* on;
  ~last_word() {
    if (on->waiter)
      on->fire();
  }
};
vtr::task<int> says_on_its_way_out(event& never, event& on) {
  const last_word then{&on};
  co_await never;
  co_return 1;
}
} // namespace

TEST_CASE("coro: a task of a vector that ends another while they are destroyed resumes nobody") {
  event never, on;
  int sum = 0;
  std::vector<vtr::task<int>> two;
  two.push_back(later(on, 1));
  two.push_back(says_on_its_way_out(never, on)); // which goes first
  const auto waiting = vtr::make_detached(add(std::move(two), sum));
  waiting.resume();
  CHECK(static_cast<bool>(on.waiter));
  waiting.destroy();
  CHECK_EQ(sum, 0);
  CHECK(!on.waiter);
}

namespace {
vtr::task<void> put(std::allocator_arg_t, frames_type&, event& on, int n, int& place) {
  co_await on;
  if (n < 0)
    throw std::runtime_error(std::to_string(n));
  place = n;
}
struct row_seen {
  std::array<int, 3> places{};
  std::string thrown;
  int left = 0; // tasks that are still in the row behind the wait
  bool done = false;
};
vtr::task<void> put_all(std::allocator_arg_t, frames_type& frames, std::array<event, 3>& on,
                        std::array<int, 3> numbers, row_seen& out) {
  std::array<vtr::task<void>, 3> puts;
  for (std::size_t i = 0; i < 3; ++i)
    puts[i] = put(std::allocator_arg, frames, on[i], numbers[i], out.places[i]);
  try {
    co_await vtr::when_all(std::allocator_arg, frames, std::span(puts));
  } catch (const std::runtime_error& e) {
    out.thrown = e.what();
  } catch (const vtr::out_of_space&) {
    out.thrown = "out of space";
  }
  for (const vtr::task<void>& each : puts)
    out.left += each.valid() ? 1 : 0;
  out.done = true;
}
} // namespace

TEST_CASE("coro: when_all of a span runs its tasks, and leaves the places empty") {
  frames_type frames;
  std::array<event, 3> on;
  row_seen out;
  vtr::start_detached(put_all(std::allocator_arg, frames, on, {4, 5, 6}, out));
  CHECK_EQ(frames.allocations, 7u);
  for (const std::size_t i : {1u, 2u, 0u}) {
    CHECK(!out.done);
    on[i].fire();
  }
  CHECK(out.done);
  CHECK(out.places == std::array<int, 3>({4, 5, 6}));
  CHECK_EQ(out.left, 0);
  CHECK_EQ(frames.in_use(), 0u);

  row_seen failed;
  vtr::start_detached(put_all(std::allocator_arg, frames, on, {4, -5, -6}, failed));
  for (const std::size_t i : {2u, 1u, 0u})
    on[i].fire();
  CHECK_EQ(failed.thrown, std::string("-6"));
  CHECK_EQ(failed.left, 0);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("coro: a when_all of a span that is refused a frame leaves the tasks where they are") {
  for (std::size_t given = 4; given < 7; ++given) { // behind the parent's and the three tasks'
    frames_type frames;
    std::array<event, 3> on;
    row_seen out;
    frames.refuse_after = given;
    frames.refusals = 1;
    vtr::start_detached(put_all(std::allocator_arg, frames, on, {4, 5, 6}, out));
    CHECK_EQ(out.thrown, std::string("out of space"));
    CHECK_EQ(out.left, 3);
    CHECK(!on[0].waiter);
    CHECK_EQ(frames.in_use(), 0u);
  }
}

TEST_CASE("coro: a coroutine destroyed while it waits for a span takes the tasks with it") {
  frames_type frames;
  std::array<event, 3> on;
  row_seen out;
  const auto waiting = vtr::make_detached(put_all(std::allocator_arg, frames, on, {4, 5, 6}, out));
  waiting.resume();
  on[1].fire();
  waiting.destroy();
  CHECK(!out.done);
  CHECK_EQ(frames.in_use(), 0u);
}

namespace {
vtr::task<void> wait_for(std::allocator_arg_t, frames_type& frames, std::span<vtr::task<void>> all,
                         std::string& said) {
  try {
    co_await vtr::when_all(std::allocator_arg, frames, all);
    said = "done";
  } catch (const vtr::out_of_space&) {
    said = "out of space";
  }
}
} // namespace

TEST_CASE("coro: the tasks of a span that was refused a frame can still be run") {
  frames_type frames;
  std::array<event, 3> on;
  std::array<int, 3> places{};
  std::string said;
  std::array<vtr::task<void>, 3> puts;
  for (std::size_t i = 0; i < 3; ++i)
    puts[i] = put(std::allocator_arg, frames, on[i], 7, places[i]);
  frames.refuse_after = 3; // the waiting one's, and those around two tasks, are there
  frames.refusals = 1;
  vtr::start_detached(wait_for(std::allocator_arg, frames, puts, said));
  CHECK_EQ(said, std::string("out of space"));
  CHECK_EQ(frames.in_use(), 3u);
  // One by itself, as a runner does it, and the others by another wait.
  puts[0].handle().resume();
  on[0].fire();
  CHECK(puts[0].done());
  vtr::start_detached(wait_for(std::allocator_arg, frames, std::span(puts).subspan<1>(), said));
  on[1].fire();
  on[2].fire();
  CHECK_EQ(said, std::string("done"));
  CHECK(places == std::array<int, 3>({7, 7, 7}));
}

TEST_CASE("coro: what is put into the place of a task that has ended stays there") {
  frames_type frames;
  std::array<event, 3> on;
  std::array<int, 3> places{};
  for (const bool given_up : {false, true}) {
    std::string said;
    std::array<vtr::task<void>, 2> puts;
    for (std::size_t i = 0; i < 2; ++i)
      puts[i] = put(std::allocator_arg, frames, on[i], 7, places[i]);
    const auto waiting = vtr::make_detached(wait_for(std::allocator_arg, frames, puts, said));
    waiting.resume();
    on[0].fire();
    CHECK(!puts[0].valid());
    puts[0] = put(std::allocator_arg, frames, on[2], 7, places[2]);
    if (given_up)
      waiting.destroy();
    else
      on[1].fire();
    CHECK_EQ(said, std::string(given_up ? "" : "done"));
    CHECK(puts[0].valid());
    CHECK(!puts[1].valid());
    CHECK_EQ(frames.in_use(), 1u);
  }
}

TEST_CASE("coro: a task of a span that is given up or moved away in the wait panics") {
  const auto during = [](auto act) {
    return vtr::testing::panics_with([act] {
      frames_type frames;
      std::array<event, 2> on;
      std::array<int, 2> places{};
      std::string said;
      std::array<vtr::task<void>, 2> puts;
      for (std::size_t i = 0; i < 2; ++i)
        puts[i] = put(std::allocator_arg, frames, on[i], 7, places[i]);
      vtr::start_detached(wait_for(std::allocator_arg, frames, puts, said));
      act(puts, on);
    });
  };
  const auto given_up = during([](auto& puts, auto&) { puts[1] = {}; });
  CHECK(given_up.first);
  CHECK(given_up.second.contains("a task of the span was given up while it is waited for"));
  const auto moved = during([](auto& puts, auto& on) {
    const vtr::task<void> mine = std::move(puts[1]);
    on[1].fire();
  });
  CHECK(moved.first);
  CHECK(moved.second.contains("a task of the span was moved away while it is waited for"));
}

namespace {
vtr::task<void> takes_away(std::array<vtr::task<void>, 2>& puts, vtr::task<void>& to) {
  to = std::move(puts[1]);
  co_return;
}
vtr::task<void> ends_at_once() { co_return; }
vtr::task<void> waits_twice() {
  std::vector<vtr::task<void>> one;
  one.push_back(ends_at_once());
  auto waits = vtr::when_all(std::move(one));
  co_await waits;
  co_await waits;
}
} // namespace

TEST_CASE("coro: a task that takes another out of its span before that has begun panics") {
  const auto [ended, said] = vtr::testing::panics_with([] {
    frames_type frames;
    std::string out;
    std::array<vtr::task<void>, 2> puts;
    vtr::task<void> to;
    event on;
    int place = 0;
    puts[0] = takes_away(puts, to);
    puts[1] = put(std::allocator_arg, frames, on, 7, place);
    vtr::start_detached(wait_for(std::allocator_arg, frames, puts, out));
  });
  CHECK(ended);
  CHECK(said.contains("a task of the span was moved away while it is waited for"));
}

TEST_CASE("coro: a when_all of a vector that is awaited twice panics") {
  const auto [ended, said] = vtr::testing::panics_with([] { vtr::start_detached(waits_twice()); });
  CHECK(ended);
  CHECK(said.contains("when_all: awaited a second time"));
}

namespace {
// A permit, which lets another go on when it goes.
struct permit {
  event* next;
  bool* gone; // set when its end is over
  explicit permit(event* waits, bool* ended = nullptr) : next(waits), gone(ended) {}
  permit(permit&& from) noexcept
      : next(std::exchange(from.next, nullptr)), gone(std::exchange(from.gone, nullptr)) {}
  permit& operator=(permit&&) = delete;
  ~permit() {
    if (next != nullptr && next->waiter)
      next->fire();
    if (gone != nullptr)
      *gone = true;
  }
};
vtr::task<void> sees(std::vector<vtr::task<int>> numbers, const bool& gone, bool& saw) {
  (void)co_await vtr::when_all(std::move(numbers));
  saw = gone;
}
vtr::task<int> holds(event& on, permit /*until it ends*/) {
  co_await on;
  co_return 1;
}
struct no_longer_waits {
  event* on;
  ~no_longer_waits() { on->waiter = {}; }
};
vtr::task<permit> gives(event& on, event* next) {
  const no_longer_waits at_the_end{&on};
  co_await on;
  co_return permit(next);
}
vtr::task<void> takes_permits(event& on, event& free, bool& done) {
  std::vector<vtr::task<permit>> both;
  both.push_back(gives(free, nullptr));
  both.push_back(gives(on, &free));
  (void)co_await vtr::when_all(std::move(both));
  done = true;
}
} // namespace

TEST_CASE("coro: what a task of a vector was given by value goes when the task ends") {
  event on, free;
  int sum = 0;
  std::vector<vtr::task<int>> two;
  two.push_back(later(free, 1)); // which waits for the permit
  two.push_back(holds(on, permit(&free)));
  vtr::start_detached(add(std::move(two), sum));
  CHECK_EQ(sum, 0);
  on.fire();
  CHECK_EQ(sum, 3);
}

TEST_CASE("coro: the parent goes on when a permit that ends the last task has gone itself") {
  event on, free;
  bool gone = false, saw = false;
  std::vector<vtr::task<int>> two;
  two.push_back(later(free, 1));
  two.push_back(holds(on, permit(&free, &gone)));
  vtr::start_detached(sees(std::move(two), gone, saw));
  on.fire();
  CHECK(gone);
  CHECK(saw);
}

TEST_CASE("coro: a result that ends the last task while its parent is destroyed resumes nobody") {
  event on, free;
  bool done = false;
  const auto waiting = vtr::make_detached(takes_permits(on, free, done));
  waiting.resume();
  on.fire(); // the permit lies among the results now
  CHECK(static_cast<bool>(free.waiter));
  waiting.destroy();
  CHECK(!done);
}

namespace {
// A standard allocator that counts what is taken from its memory, and can refuse.
struct counted_memory {
  int taken = 0;
  int refuse_at = 0; // the piece, counted from 1; none when it is 0
};
template <class T>
struct counted {
  using value_type = T;
  counted_memory* memory;
  explicit counted(counted_memory& from) : memory(&from) {}
  template <class U>
  counted(const counted<U>& other) // NOLINT(google-explicit-constructor)
      : memory(other.memory) {}
  T* allocate(std::size_t n) {
    if (++memory->taken == memory->refuse_at)
      throw std::bad_alloc();
    return std::allocator<T>().allocate(n);
  }
  void deallocate(T* at, std::size_t n) { std::allocator<T>().deallocate(at, n); }
  template <class U>
  bool operator==(const counted<U>& other) const {
    return memory == other.memory;
  }
};
vtr::task<int> counts_itself(int n, int& ran) {
  ++ran;
  co_return n;
}
vtr::task<void> add_there(counted_memory& from, int& ran, int& sum) {
  std::vector<vtr::task<int>, counted<vtr::task<int>>> numbers{counted<vtr::task<int>>(from)};
  numbers.reserve(3);
  for (int i = 1; i < 4; ++i)
    numbers.push_back(counts_itself(i, ran));
  try {
    const std::vector<int, counted<int>> all = co_await vtr::when_all(std::move(numbers));
    sum = std::accumulate(all.begin(), all.end(), 0);
  } catch (const std::bad_alloc&) {
    sum = -1;
  }
}
} // namespace

TEST_CASE("coro: the results of a vector come from the memory that its tasks are in") {
  counted_memory from;
  int ran = 0;
  int sum = 0;
  vtr::start_detached(add_there(from, ran, sum));
  CHECK_EQ(sum, 6);
  CHECK_EQ(ran, 3);
  CHECK_EQ(from.taken, 3); // the tasks, the places and the results
}

TEST_CASE("coro: a vector whose results find no room throws, and has run no task") {
  for (const int piece : {2, 3}) {
    counted_memory from{.taken = 0, .refuse_at = piece};
    int ran = 0;
    int sum = 0;
    vtr::start_detached(add_there(from, ran, sum));
    CHECK_EQ(sum, -1);
    CHECK_EQ(ran, 0);
  }
}

namespace {
// How many coroutines wait, from the one that asks outward.
struct depth {
  std::size_t frames = 0;
  bool await_ready() const noexcept { return false; }
  template <class P>
  bool await_suspend(std::coroutine_handle<P> h) noexcept {
    bool more = false;
    frames = vtr::walk_awaiters(h.promise(), 16, [](std::uintptr_t) {}, more);
    return false;
  }
  [[nodiscard]] int await_resume() const noexcept { return static_cast<int>(frames); }
};
vtr::task<int> looks_outward() { co_return co_await depth{}; }
vtr::task<void> asks_for_two(std::vector<int>& seen) {
  std::vector<vtr::task<int>> two;
  two.push_back(looks_outward());
  two.push_back(looks_outward());
  seen = co_await vtr::when_all(std::move(two));
}
vtr::task<void> asks_for_that(std::vector<int>& seen) { co_await asks_for_two(seen); }
} // namespace

TEST_CASE("coro: the chain of who waits leads from a task of a vector to its parent and on") {
  std::vector<int> seen;
  vtr::start_detached(asks_for_that(seen));
  // The task, the frame around it, the two above, and the one that was started for them.
  CHECK(seen == std::vector<int>({5, 5}));
}

TEST_CASE("coro: a vector with a task in it that is empty or has ended panics, and says so") {
  for (const bool has_ended : {false, true}) {
    const auto [ended, said] = vtr::testing::panics_with([has_ended] {
      int sum = 0;
      std::vector<vtr::task<int>> one(1);
      if (has_ended) {
        one[0] = at_once(1);
        one[0].handle().resume();
      }
      vtr::start_detached(add(std::move(one), sum));
    });
    CHECK(ended);
    CHECK(said.contains("when_all: a task in the row is empty, or has run already"));
  }
}
