// What io::within cannot give a limit is refused when it is compiled (within.hpp): one
// refusal per VTR_CASE, each failing with the diagnostic that its CMake test expects
// (CMakeLists.txt); case 0 must compile.
#include <coroutine>
#include <expected>
#include <vtr/io/within.hpp>

namespace {
#if VTR_CASE == 0
enum class failure { canceled, timed_out };
#else
enum class failure { canceled, timeout };
#endif
struct answer {
  int value = 0;
  bool canceled = false;
};

#if VTR_CASE == 2
using result = answer;
#elif VTR_CASE == 3
using result = void;
#else
using result = std::expected<int, failure>;
#endif

struct operation {
  bool await_ready() noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) noexcept {}
  result await_resume() noexcept { return result(); }
};

struct timers {
  vtr::time::instant now() noexcept { return {}; }
  struct sleep {
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    vtr::io::outcome<void> await_resume() noexcept { return {}; }
  };
  sleep sleep_until(vtr::time::instant, vtr::io::cancel_token) noexcept { return {}; }
  struct deadline {
    deadline(timers&, vtr::io::cancel_source&, vtr::time::instant) noexcept {}
  };
};

[[maybe_unused]] void limited(timers& time) {
  auto waiting = vtr::io::within(time, vtr::time::seconds(1),
                                 [](vtr::io::cancel_token) { return operation{}; });
  (void)waiting.await_ready();
}
} // namespace
