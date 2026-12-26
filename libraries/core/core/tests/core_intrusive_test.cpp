// The intrusive list and queue where an element is copied, assigned, destroyed or taken out
// during a loop. Order, removal and misuse of a linked element are in core_test.cpp.
#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
struct item : vtr::list_hook, vtr::queue_hook {
  int value;
  explicit item(int x) : value(x) {}
};
struct guest : vtr::auto_unlink_hook {
  int value;
  explicit guest(int x) : value(x) {}
};
using guests = vtr::intrusive_list<guest>;
using queue = vtr::intrusive_queue<item>;

// The values in the list, in order, as the digits of a number.
int digits(const guests& list) {
  int n = 0;
  for (const guest& one : list)
    n = n * 10 + one.value;
  return n;
}
} // namespace

static_assert(std::ranges::forward_range<guests> && std::ranges::forward_range<const guests>);
static_assert(std::is_same_v<std::ranges::range_reference_t<const guests>, const guest&>);
static_assert(sizeof(vtr::list_hook) == 2 * sizeof(void*));
static_assert(sizeof(vtr::auto_unlink_hook) == sizeof(vtr::list_hook));

TEST_CASE("core: a copy of a linked element is in no list, and the list keeps its elements") {
  item a{1}, b{2}, c{3};
  vtr::intrusive_list<item> list;
  list.push_back(a);
  list.push_back(b);
  list.push_back(c);
  const item copy = b;
  const item moved = std::move(b);
  CHECK(!copy.linked());
  CHECK(!moved.linked());
  CHECK_EQ(copy.value, 2);
  CHECK(b.linked()); // NOLINT(bugprone-use-after-move): its place does not move
  CHECK_EQ(list.size(), 3u);
  while (list.pop_front()) {
  }
}

TEST_CASE("core: assigning to an element leaves each side's own links") {
  item a{1}, b{2}, free{9};
  vtr::intrusive_list<item> list;
  list.push_back(a);
  list.push_back(b);
  a = free; // a stays where it is, with the other's value
  CHECK(a.linked());
  CHECK_EQ(a.value, 9);
  free = b; // and what was in no list still is in none
  CHECK(!free.linked());
  CHECK_EQ(free.value, 2);
  a = std::move(b);
  CHECK_EQ(list.size(), 2u);
  CHECK(list.pop_front() == &a);
  CHECK(list.pop_front() == &b); // NOLINT(bugprone-use-after-move): its place does not move
  CHECK(list.empty());
}

TEST_CASE("core: a copy of a queued element is in no queue, and assigning cuts no queue") {
  item a{1}, b{2}, free{9};
  queue q;
  q.push(a);
  q.push(b);
  const item copy = a;
  CHECK(!copy.queued());
  a = free;
  free = b;
  CHECK(!free.queued());
  CHECK(q.pop() == &a);
  CHECK(q.pop() == &b);
  CHECK(q.pop() == nullptr);
}

TEST_CASE("core: a queue cannot be copied, which would give two over the same elements") {
  CHECK(!std::is_copy_constructible_v<queue>);
  CHECK(!std::is_copy_assignable_v<queue>);
  CHECK(std::is_nothrow_move_constructible_v<queue>);
}

TEST_CASE("core: a queue that moves takes its elements along, and pushes go on behind them") {
  item a{1}, b{2};
  queue from;
  from.push(a);
  queue to(std::move(from));
  CHECK(from.empty()); // NOLINT(bugprone-use-after-move): empty by contract
  to.push(b);
  CHECK(to.pop() == &a);
  CHECK(to.pop() == &b);
  CHECK(to.empty());
}

TEST_CASE("core: a queue destroyed with an element in it panics") {
  CHECK(vtr::testing::panics([] {
    item a{1};
    {
      queue q;
      q.push(a);
    }
    vtr::testing::exit_child(0);
  }));
}

TEST_CASE("core: an element with auto_unlink_hook leaves its list wherever it stands in it") {
  guests list;
  std::optional<guest> first(std::in_place, 1), middle(std::in_place, 2), last(std::in_place, 3);
  guest stays{4};
  list.push_back(*first);
  list.push_back(*middle);
  list.push_back(stays);
  list.push_back(*last);
  CHECK_EQ(digits(list), 1243);
  middle.reset();
  CHECK_EQ(digits(list), 143);
  last.reset();
  CHECK_EQ(digits(list), 14);
  first.reset();
  CHECK_EQ(digits(list), 4);
  list.push_back(first.emplace(5)); // the ends are whole again
  CHECK_EQ(digits(list), 45);
  CHECK_EQ(list.size(), 2u);
}

TEST_CASE("core: an element with auto_unlink_hook that is in no list ends in peace") {
  guests list;
  guest in{1};
  list.push_back(in);
  {
    const guest never{2};
  }
  {
    const guest copy = in;
  } // a copy is in no list: its end does not cut this one
  CHECK_EQ(digits(list), 1);
  list.erase(in); // taken out by hand first
  CHECK(list.empty());
}

TEST_CASE("core: a loop over a list goes front to back, and over an empty one not at all") {
  guests list;
  for (guest& one : list)
    one.value = 0;
  CHECK_EQ(digits(list), 0);
  guest a{1}, b{2}, c{3};
  list.push_back(b);
  list.push_back(c);
  list.push_front(a);
  for (guest& one : list)
    one.value += 4;
  CHECK_EQ(digits(list), 567);
  CHECK_EQ(list.begin()->value, 5);
  const auto second = std::next(list.begin());
  CHECK_EQ(second->value, 6);
  auto at = list.begin();
  CHECK(at++ == list.begin());
  CHECK(at == second);
  CHECK(std::ranges::find(list, 7, &guest::value) == std::next(second));
  CHECK(std::ranges::find(list, 8, &guest::value) == list.end());
}

TEST_CASE("core: a loop over a list may take out the current element, and destroy it") {
  guests list;
  std::array<std::optional<guest>, 5> all;
  for (int i = 0; i < 5; ++i)
    list.push_back(all[static_cast<std::size_t>(i)].emplace(i + 1));
  int seen = 0;
  for (guest& one : list) {
    seen = seen * 10 + one.value;
    if (one.value == 2 || one.value == 5)
      list.erase(one);
    else if (one.value != 3)
      all[static_cast<std::size_t>(one.value - 1)].reset(); // 1 and 4: storage and all
  }
  CHECK_EQ(seen, 12345);
  CHECK_EQ(digits(list), 3);
}

TEST_CASE("core: an element goes in right before another one, at the front and further on") {
  guests list;
  guest a{1}, b{2}, c{3}, d{4};
  list.push_back(d);
  CHECK(&list.back() == &d);
  list.insert(d, b); // before the only one
  list.insert(d, c);
  list.insert(b, a); // before the first
  CHECK_EQ(digits(list), 1234);
  CHECK(&list.front() == &a && &list.back() == &d);
  list.erase(d);
  CHECK(&list.back() == &c);
  list.push_back(d); // the links hold in both directions
  CHECK_EQ(digits(list), 1234);
}

TEST_CASE("core: an element does not go in before one of no list, nor before itself") {
  const auto dies = [](auto&& insert) {
    return vtr::testing::panics([&] {
      guests list;
      guest in{1}, out{2}, another{3};
      list.push_back(in);
      insert(list, in, out, another);
      vtr::testing::exit_child(0);
    });
  };
  CHECK(dies([](guests& l, guest&, guest& out, guest& another) { l.insert(out, another); }));
  CHECK(dies([](guests& l, guest& in, guest&, guest&) { l.insert(in, in); }));
  CHECK(dies([](guests& l, guest& in, guest& out, guest&) {
    l.erase(in);
    (void)l.back();
    (void)out;
  }));
}

TEST_CASE("core: a loop over a list panics when its body took out the next element") {
  CHECK(vtr::testing::panics([] {
    guests list;
    guest a{1}, b{2}, c{3};
    list.push_back(a);
    list.push_back(b);
    list.push_back(c);
    for (guest& one : list)
      if (&one == &a)
        list.erase(b);
    vtr::testing::exit_child(0);
  }));
}
