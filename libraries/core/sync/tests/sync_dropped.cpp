// Compiled by sync_dropped_0 to _4 (CMakeLists.txt) with -Werror: an await whose answer is
// dropped is a warning, with GCC as with Clang (cases 1 to 3), and a channel of values whose
// move may throw is an error (case 4). Case 0 uses each answer and must compile.
#include <tuple>
#include <vtr/sync/sync.hpp>

using namespace vtr;

task<void> uses_all(sync::mutex& m, sync::semaphore& s, sync::channel<int, 2>& c) {
  const auto mine = co_await m.lock();
  const auto turn = co_await s.take();
  if (!co_await c.send(1))
    co_return;
  std::ignore = co_await c.send(2);
#if VTR_CASE == 1
  co_await m.lock();
#elif VTR_CASE == 2
  co_await s.take();
#elif VTR_CASE == 3
  co_await c.send(3);
#endif
}

#if VTR_CASE == 4
struct heavy {
  heavy(heavy&& other); // may throw
};
bool is_empty(const sync::channel<heavy, 1>& c) { return c.size() == 0; }
#endif
