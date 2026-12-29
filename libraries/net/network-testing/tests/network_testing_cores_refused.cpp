// What a program on every core may not be given (vtr/net/every_core.hpp): case 0 compiles; each
// other case must fail with the message of a static_assert (the list in ../CMakeLists.txt).
#include <array>
#include <atomic>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sync/guarded.hpp>

namespace {

using namespace vtr;

struct shop {
  explicit shop(int start) : coins(start) {}
  int coins;
};
// Of a request on one core, as a type says it, and kept in a struct for all.
struct page {
  using for_one_core = void;
};
struct last_seen {
  std::string text;
  std::optional<page> of;
};
struct nested {
  int count = 0;
  last_seen last;
};
// What a guard does protect.
struct found {
  std::string name;
  std::unique_ptr<found> next;
  shop* where = nullptr;
};
struct view {
  shop& of;
};
struct switches { // no reference can be made to its members
  unsigned porch : 1 = 0;
  unsigned hall : 1 = 0;
};
// Of a core, and not for a struct in a guard.
template <class T>
struct one_part {
  int count = 0;
  T* of = nullptr;
};
template <class... T>
constexpr bool all_found = (net::detail::belongs_to_one_core<sync::guarded<one_part<T>>,
                                                             net::testing::made_up_core_network> &&
                            ...);
struct says_so { // with a stop token that only its own core uses
  io::cancel_token stop;
  using shared_by_threads = void;
};
constexpr auto program = [](auto& /*net*/, auto&... /*given*/) -> task<void> { return {}; };

} // namespace

int main() {
  net::testing::made_up_network machine;
  net::testing::made_up_cores cores(machine, 2);
  int count = 0;
#if VTR_CASE == 0
  static_assert(
      all_found<exec::open_scope, vtr::buffer_pool, vtr::paged_buffer_pool<>, alloc::page_supply,
                io::linked_cancel_source, sync::wait_list, std::coroutine_handle<>>);
  sync::guarded<switches> lamps;
  const switches at_noon;
  cores.run(program, lamps, at_noon);
  const std::string motto = "pay here";
  std::atomic<int> visitors{0};
  sync::guarded<shop> all(1);
  cores.run(program, motto, std::string("made in the call"), visitors, all,
            net::one_each<shop>(10));
  std::atomic_flag once;
  cores.run(program, once, std::atomic<int>{0}, sync::guarded<shop>(1), &std::strlen,
            std::map<std::string, std::vector<int>>{});
  shop one(1);
  sync::guarded<view> looks(one);
  cores.run(program, looks, sync::guarded<found>(), sync::guarded<says_so>(),
            sync::guarded<std::map<std::string, found>>());
#elif VTR_CASE == 1
  shop everybodys(1);
  cores.run(program, everybodys);
#elif VTR_CASE == 2
  cores.run([&](auto& /*net*/) -> task<void> {
    ++count;
    return {};
  });
#elif VTR_CASE == 3
  cores.run(program, &count);
#elif VTR_CASE == 4
  cores.run(program, std::string_view("whose?"));
#elif VTR_CASE == 5
  io::cancel_source stop;
  cores.run(program, stop.token());
#elif VTR_CASE == 6
  cores.run(program, net::one_each<shop>(count));
#elif VTR_CASE == 7
  cores.run(program, net::one_each<shop>(std::string("ten")));
#elif VTR_CASE == 8
  cores.run(program, std::make_shared<shop>(1));
#elif VTR_CASE == 9
  cores.run(program, std::function<void()>([&] { ++count; }));
#elif VTR_CASE == 10
  shop everybodys(1);
  cores.run(program, std::tie(everybodys));
#elif VTR_CASE == 11
  cores.run(program, std::vector<int*>{&count});
#elif VTR_CASE == 12
  std::atomic<int*> where{&count};
  cores.run(program, where);
#elif VTR_CASE == 13
  cores.run(program, std::array<std::optional<std::string_view>, 1>{"whose?"});
#elif VTR_CASE == 14
  cores.run(program, net::one_each<shop>(std::atomic<int>{1}));
#elif VTR_CASE == 15
  cores.run(program, sync::guarded<nested>());
#elif VTR_CASE == 16
  sync::guarded<std::vector<vtr::lease>> bodies;
  cores.run(program, bodies);
#elif VTR_CASE == 17
  sync::guarded<std::map<int, io::cancel_source*>> stops;
  cores.run(program, stops);
#elif VTR_CASE == 18
  const last_seen last;
  cores.run(program, last);
#endif
  return count;
}
