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
#include <vtr/coro/task.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/sync/guarded.hpp>

namespace {

using namespace vtr;

struct shop {
  explicit shop(int start) : coins(start) {}
  int coins;
};
constexpr auto program = [](auto& /*net*/, auto&... /*given*/) -> task<void> { return {}; };

} // namespace

int main() {
  net::testing::made_up_network machine;
  net::testing::made_up_cores cores(machine, 2);
  int count = 0;
#if VTR_CASE == 0
  const std::string motto = "pay here";
  std::atomic<int> visitors{0};
  sync::guarded<shop> all(1);
  cores.run(program, motto, std::string("made in the call"), visitors, all,
            net::one_each<shop>(10));
  std::atomic_flag once;
  cores.run(program, once, std::atomic<int>{0}, sync::guarded<shop>(1), &std::strlen,
            std::map<std::string, std::vector<int>>{});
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
#endif
  return count;
}
