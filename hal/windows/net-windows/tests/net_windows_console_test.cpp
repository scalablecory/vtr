// system_network::ctrl_c, with keys that are pressed in a console of this test's own: Windows
// sends them to every program of a console. So the test starts itself again, in one without a
// window.
#include <cstdlib>
#include <string>
#include <tuple>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

using namespace vtr;
using namespace vtr::literals;
using net::system_network;

namespace {

constexpr const char* role = "VTR_CONSOLE_TEST_ROLE"; // set in the program that is started

struct heard {
  bool first = false, second = false;
};

task<void> press(DWORD key, int times, io::cancel_source& stop) {
  for (int i = 0; i < times; ++i)
    CHECK(::GenerateConsoleCtrlEvent(key, 0) != 0);
  if (times == 0)
    stop.request_cancel();
  // The second ends the program, on the thread that Windows calls the handler on. The loop stands
  // still meanwhile, so both calls still wait: when they have returned, the handler is gone, and
  // Windows ends the program without being told to.
  if (times > 1)
    ::Sleep(5'000);
  co_return;
}
// Two calls wait; then the key is pressed, `times` times, or the calls are stopped.
task<heard> wait_twice(system_network& net, DWORD key, int times) {
  heard out;
  io::cancel_source stop;
  std::tie(out.first, out.second, std::ignore) = co_await when_all(
      net.ctrl_c(stop.token()), net.ctrl_c(stop.token()), press(key, times, stop));
  co_return out;
}
heard waited(DWORD key, int times) {
  return net::run([&](auto& net) { return wait_twice(net, key, times); });
}

// This test, started again for `part`: how it ended.
DWORD in_own_console(const char* part) {
  char path[MAX_PATH];
  (void)::GetModuleFileNameA(nullptr, path, sizeof path);
  std::string line = "\"" + std::string(path) + "\" \"net windows console: " + part + "\"";
  (void)::SetEnvironmentVariableA(role, part);
  ::STARTUPINFOA start{};
  start.cb = sizeof start;
  ::PROCESS_INFORMATION made{};
  const BOOL started = ::CreateProcessA(path, line.data(), nullptr, nullptr, FALSE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &start, &made);
  (void)::SetEnvironmentVariableA(role, nullptr);
  REQUIRE(started);
  DWORD code = STILL_ACTIVE;
  if (::WaitForSingleObject(made.hProcess, 30'000) != WAIT_OBJECT_0)
    (void)::TerminateProcess(made.hProcess, 99);
  (void)::GetExitCodeProcess(made.hProcess, &code);
  ::CloseHandle(made.hThread);
  ::CloseHandle(made.hProcess);
  return code;
}
bool started_again() { return ::GetEnvironmentVariableA(role, nullptr, 0) != 0; }

} // namespace

TEST_CASE("net windows console: heard by all") {
  if (!started_again()) {
    CHECK_EQ(in_own_console("heard by all"), 0u);
    return;
  }
  for (const DWORD key : {CTRL_C_EVENT, CTRL_BREAK_EVENT, CTRL_C_EVENT}) {
    const heard one = waited(key, 1);
    CHECK(one.first);
    CHECK(one.second);
  }
  const heard stopped = waited(CTRL_C_EVENT, 0);
  CHECK(!stopped.first);
  CHECK(!stopped.second);
}

TEST_CASE("net windows console: the second one ends the program") {
  if (!started_again()) {
    CHECK_EQ(in_own_console("the second one ends the program"),
             static_cast<DWORD>(STATUS_CONTROL_C_EXIT));
    return;
  }
  (void)waited(CTRL_C_EVENT, 2);
}
