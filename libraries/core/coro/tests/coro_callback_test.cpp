// vtr::callback: the answer, a failure and the undo, and a `done` that is called twice, too
// late, or after another wait has got its place (callback.hpp).
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
template <class T>
using kept = std::optional<vtr::callback_done<T>>; // what a source holds

template <class T>
struct outcome {
  std::optional<T> value;
  std::string thrown;
  vtr::errc code{};
  bool ended = false;
};

template <class T, class Begin>
vtr::task<void> wait_for(Begin begin, outcome<T>& out) {
  try {
    out.value.emplace(co_await vtr::callback<T>(begin));
  } catch (const vtr::connection_failure& e) {
    out.thrown = "connection_failure";
    out.code = e.code();
  } catch (const std::exception& e) {
    out.thrown = e.what();
  }
  out.ended = true;
}
// Holds what it gets in `source`.
vtr::task<void> ask(kept<int>& source, outcome<int>& out) {
  return wait_for<int>([&source](auto done) { source = done; }, out);
}
// The same, and `undone` counts how often it was taken back.
vtr::task<void> ask_with_undo(kept<int>& source, int& undone, outcome<int>& out) {
  return wait_for<int>(
      [&source, &undone](auto done) {
        source = done;
        return [&undone]() noexcept { ++undone; };
      },
      out);
}
unsigned long long allocations() {
  return static_cast<unsigned long long>(vtr::alloc::default_pool::stats().allocations);
}
} // namespace

TEST_CASE("callback: the await gives what the source answers, later or at once") {
  kept<int> source;
  outcome<int> later, at_once;
  vtr::start_detached(ask(source, later));
  CHECK(!later.ended);
  (*source)(1299);
  CHECK(later.ended);
  CHECK_EQ(later.value.value_or(0), 1299);

  vtr::start_detached(wait_for<int>([](auto done) { done(7); }, at_once));
  CHECK(at_once.ended);
  CHECK_EQ(at_once.value.value_or(0), 7);
}

namespace {
vtr::task<void> tick(kept<void>& source, bool& ended) {
  co_await vtr::callback([&](auto done) { source = done; });
  ended = true;
}
} // namespace
TEST_CASE("callback: an answer without a value, and one that can only be moved") {
  kept<void> source;
  bool ended = false;
  vtr::start_detached(tick(source, ended));
  CHECK(!ended);
  (*source)();
  CHECK(ended);

  kept<std::unique_ptr<int>> parcel;
  outcome<std::unique_ptr<int>> out;
  vtr::start_detached(wait_for<std::unique_ptr<int>>([&parcel](auto done) { parcel = done; }, out));
  (*parcel)(std::make_unique<int>(5));
  REQUIRE(out.value.has_value());
  CHECK_EQ(**out.value, 5);
}

TEST_CASE("callback: a failure is thrown from the await, as the kind that it was") {
  kept<int> source;
  outcome<int> kind, other, at_once;
  vtr::start_detached(ask(source, kind));
  source->fail(vtr::connection_failure(vtr::errc::timed_out));
  CHECK_EQ(kind.thrown, std::string("connection_failure"));
  CHECK(kind.code == vtr::errc::timed_out);
  CHECK(!kind.value.has_value());

  vtr::start_detached(ask(source, other));
  source->fail(std::make_exception_ptr(std::runtime_error("no signal")));
  CHECK_EQ(other.thrown, std::string("no signal"));

  vtr::start_detached(wait_for<int>(
      [](auto done) { done.fail(vtr::connection_failure(vtr::errc::timed_out)); }, at_once));
  CHECK_EQ(at_once.thrown, std::string("connection_failure"));
}

TEST_CASE("callback: the first call counts, and the later ones do nothing") {
  kept<int> source;
  outcome<int> out, inside;
  vtr::start_detached(ask(source, out));
  (*source)(1);
  (*source)(2);
  source->fail(vtr::connection_failure(vtr::errc::timed_out));
  CHECK_EQ(out.value.value_or(0), 1);
  CHECK_EQ(out.thrown, std::string());

  vtr::start_detached(wait_for<int>(
      [](auto done) {
        done(3);
        done(4);
      },
      inside));
  CHECK_EQ(inside.value.value_or(0), 3);
}

TEST_CASE("callback: an undo runs once when the coroutine is destroyed, never after an answer") {
  kept<int> source;
  int undone = 0;
  outcome<int> answered, destroyed;
  vtr::start_detached(ask_with_undo(source, undone, answered));
  (*source)(1);
  CHECK(answered.ended);
  CHECK_EQ(undone, 0);

  auto running = vtr::make_detached(ask_with_undo(source, undone, destroyed));
  running.resume();
  CHECK_EQ(undone, 0);
  running.destroy();
  CHECK_EQ(undone, 1);
  (*source)(2); // too late: nobody is there
  CHECK(!destroyed.ended);
  CHECK_EQ(undone, 1);
}

TEST_CASE("callback: a late call does not reach the wait that got the place") {
  kept<int> old, fresh;
  outcome<int> gone, waiting;
  auto running = vtr::make_detached(ask(old, gone));
  running.resume();
  running.destroy();
  const auto before = vtr::detail::list_wait(&gone); // the place that the next wait gets
  CHECK(vtr::detail::take_wait(before) == &gone);
  vtr::start_detached(ask(fresh, waiting));
  const auto after = vtr::detail::list_wait(&gone);
  CHECK(after.place != before.place); // so it is taken: the new wait has it
  CHECK(vtr::detail::take_wait(after) == &gone);

  (*old)(7);
  old->fail(vtr::connection_failure(vtr::errc::timed_out));
  CHECK(!waiting.ended);
  CHECK(!gone.ended);
  (*fresh)(8);
  CHECK_EQ(waiting.value.value_or(0), 8);
}

TEST_CASE("callback: what begin throws comes out of the await, and its done is dead") {
  kept<int> source;
  outcome<int> out;
  int undone = 0;
  vtr::start_detached(wait_for<int>(
      [&](auto done) {
        source = done;
        if (source)
          throw std::runtime_error("the line is out of order");
        return [&undone]() noexcept { ++undone; };
      },
      out));
  CHECK_EQ(out.thrown, std::string("the line is out of order"));
  (*source)(1);
  CHECK(!out.value.has_value());
  CHECK_EQ(undone, 0);
}

namespace {
// A value that cannot always be made.
struct fragile {
  int number;
  explicit fragile(int n) : number(n) {
    if (n < 0)
      throw std::runtime_error("no room for the answer");
  }
};
// Calls `done` as a source does; true when that threw.
bool throws_at_the_source(const vtr::callback_done<fragile>& done, int n) {
  try {
    done(n);
  } catch (const std::runtime_error&) {
    return true;
  }
  return false;
}
} // namespace
TEST_CASE("callback: an answer that cannot be made is thrown from the await, not at the source") {
  kept<fragile> source;
  int undone = 0;
  outcome<fragile> later, at_once, fine;
  const auto keep = [&](auto done) {
    source = done;
    return [&undone]() noexcept { ++undone; };
  };
  vtr::start_detached(wait_for<fragile>(keep, later));
  CHECK(!throws_at_the_source(*source, -1));
  CHECK(later.ended);
  CHECK_EQ(later.thrown, std::string("no room for the answer"));
  CHECK(!later.value.has_value());
  CHECK_EQ(undone, 0); // it was answered

  bool thrown_in_begin = true;
  vtr::start_detached(wait_for<fragile>(
      [&](auto done) { thrown_in_begin = throws_at_the_source(done, -1); }, at_once));
  CHECK(!thrown_in_begin);
  CHECK(at_once.ended);
  CHECK_EQ(at_once.thrown, std::string("no room for the answer"));

  vtr::start_detached(wait_for<fragile>(keep, fine));
  (*source)(4);
  REQUIRE(fine.value.has_value());
  CHECK_EQ(fine.value->number, 4);
}

namespace {
// An undo that must stay where `begin` made it.
struct fixed_undo {
  int* undone;
  explicit fixed_undo(int& count) : undone(&count) {}
  fixed_undo(fixed_undo&& other) : undone(other.undone) { throw std::runtime_error("moved"); }
  void operator()() noexcept { ++*undone; }
};
} // namespace
TEST_CASE("callback: the undo is not moved, so the source is never asked without one") {
  kept<int> source;
  int undone = 0;
  outcome<int> out;
  auto running = vtr::make_detached(wait_for<int>(
      [&](auto done) {
        source = done;
        return fixed_undo(undone);
      },
      out));
  running.resume();
  CHECK_EQ(out.thrown, std::string());
  REQUIRE(!out.ended);
  running.destroy();
  CHECK_EQ(undone, 1);
}

TEST_CASE("callback: more waits at once than a row of the table holds, each with its answer") {
  constexpr std::size_t n = 200;
  std::vector<kept<int>> sources(n);
  std::vector<outcome<int>> out(n);
  for (std::size_t i = 0; i < n; ++i)
    vtr::start_detached(ask(sources[i], out[i]));
  for (std::size_t i = n; i-- > 0;)
    (*sources[i])(static_cast<int>(i));
  std::size_t right = 0;
  for (std::size_t i = 0; i < n; ++i)
    right += out[i].value.value_or(-1) == static_cast<int>(i);
  CHECK_EQ(right, n);
}

namespace {
vtr::task<void> sum_up(int times, std::function<void()>& source, int& sum) {
  for (int i = 0; i < times; ++i)
    sum +=
        co_await vtr::callback<int>([&source, i](auto done) { source = [done, i] { done(i); }; });
}
} // namespace
TEST_CASE("callback: a wait allocates nothing, however often its place is used") {
  std::function<void()> source;
  int sum = 0;
  vtr::start_detached(sum_up(1000, source, sum));
  const auto before = allocations();
  for (int i = 0; i < 999; ++i)
    std::exchange(source, nullptr)();
  CHECK_EQ(allocations(), before);
  std::exchange(source, nullptr)();
  CHECK_EQ(sum, 499500);
  // One place was used a thousand times: the next wait's is among the first ones.
  const auto next = vtr::detail::list_wait(&sum);
  CHECK(next.place < 300);
  CHECK(vtr::detail::take_wait(next) == &sum);
  CHECK(vtr::detail::take_wait(next) == nullptr);
  // Taking it twice gave its place back once: two waits do not share it.
  int here = 0, there = 0;
  const auto one = vtr::detail::list_wait(&here);
  const auto two = vtr::detail::list_wait(&there);
  CHECK(one.place != two.place);
  CHECK(vtr::detail::take_wait(one) == &here);
  CHECK(vtr::detail::take_wait(two) == &there);
}

namespace {
template <class Question>
concept awaited_where_it_lies = requires(Question& q) {
  q.operator co_await();
} || requires(Question& q) { operator co_await(q); } || requires(Question& q) { q.await_ready(); };
template <class Question>
concept awaited_at_once =
    requires(Question&& q) { static_cast<Question &&>(q).operator co_await().await_ready(); };
} // namespace
TEST_CASE("callback: one that is kept in a variable cannot be awaited there") {
  const auto begin = [](vtr::callback_done<int>) {};
  using question = decltype(vtr::callback<int>(begin));
  CHECK(awaited_at_once<question>);
  CHECK(!awaited_where_it_lies<question>);
}

namespace {
vtr::task<void> says_when_taken_back() {
  co_await vtr::callback(
      [](auto) { return []() noexcept { std::fputs("taken back\n", stderr); }; });
}
} // namespace
TEST_CASE("callback: tasks with static lifetime take their questions back when the program ends") {
  const auto end = vtr::testing::run_in_child(
      [](void*) {
        // More than the table's first row holds. The table goes with the thread, so first.
        static std::array<vtr::task<void>, 40> pages;
        for (vtr::task<void>& page : pages) {
          page = says_when_taken_back();
          page.handle().resume();
        }
        std::exit(7);
      },
      nullptr, true);
  CHECK(end.how == vtr::testing::child_end::kind::exited);
  CHECK_EQ(end.code, 7);
  std::size_t taken_back = 0;
  for (std::size_t at = 0; (at = end.text.find("taken back", at)) != std::string::npos; ++at)
    ++taken_back;
  CHECK_EQ(taken_back, 40u);
}

TEST_CASE("callback: begin takes a done, and an undo that throws nothing") {
  const auto nothing = [](vtr::callback_done<int>) {};
  const auto undo = [](vtr::callback_done<int>) { return []() noexcept {}; };
  const auto throwing = [](vtr::callback_done<int>) { return [] {}; };
  const auto number = [](vtr::callback_done<int>) { return 3; };
  const auto other = [](int) {};
  CHECK((vtr::begins_callback<decltype(nothing), int>));
  CHECK((vtr::begins_callback<decltype(undo), int>));
  CHECK((!vtr::begins_callback<decltype(throwing), int>));
  // Kept by a copy, which may throw when the source has been asked already.
  struct quiet {
    std::string text;
    void operator()() noexcept {}
  };
  CHECK((!vtr::begins_callback<const quiet& (*)(vtr::callback_done<int>), int>));
  CHECK((vtr::begins_callback < quiet && (*)(vtr::callback_done<int>), int >));
  CHECK((!vtr::begins_callback<decltype(number), int>));
  CHECK((!vtr::begins_callback<decltype(other), int>));
  CHECK((std::is_invocable_v<vtr::callback_done<int>, int>));
  CHECK((!std::is_invocable_v<vtr::callback_done<int>>));
  CHECK((!std::is_invocable_v<vtr::callback_done<int>, std::string>));
}
