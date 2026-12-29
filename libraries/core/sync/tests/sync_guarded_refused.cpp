// What is written wrongly with sync::guarded (vtr/sync/guarded.hpp). Case 0 compiles; each other
// one fails with the words that CMakeLists.txt expects.
#include <span>
#include <string>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/sync/guarded.hpp>

struct house {
  bool porch = false;
  std::string name = "home";
  int rooms[3] = {1, 2, 3};
};

int main() {
  vtr::sync::guarded<house> home;
#if VTR_CASE == 0
  home.with([](house& it) { it.porch = true; });
  return home.with([](const house& it) { return it.name; }).empty() ? 1 : 0;
#elif VTR_CASE == 1 // the object itself
  return home.with([](house& it) -> house& { return it; }).porch ? 1 : 0;
#elif VTR_CASE == 2
  return home.with([](house& it) { return &it; })->porch ? 1 : 0;
#elif VTR_CASE == 3
  return home.with([](house& it) { return std::string_view(it.name); }).empty() ? 1 : 0;
#elif VTR_CASE == 4
  return home.with([](house& it) { return std::span(it.rooms); })[0];
#elif VTR_CASE == 5 // a coroutine
  auto later = home.with([](house& it) -> vtr::task<void> {
    it.porch = true;
    co_return;
  });
  return later.done() ? 1 : 0;
#elif VTR_CASE == 6 // through a const one
  const auto& seen = home;
  seen.with([](house& it) { it.porch = true; });
  return 0;
#elif VTR_CASE == 7 // around the guard
  home.porch = true;
  return 0;
#elif VTR_CASE == 8 // a copy
  vtr::sync::guarded<house> other = home;
  return other.with([](house& it) { return it.porch; }) ? 1 : 0;
#elif VTR_CASE == 9
  vtr::sync::guarded<const house> fixed;
  return fixed.with([](const house& it) { return it.porch; }) ? 1 : 0;
#endif
}
