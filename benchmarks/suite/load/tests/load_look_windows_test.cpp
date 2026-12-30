// What a look at a server's processes and threads takes on Windows, and what it finds. The looks
// are made while another thread makes the load, maybe on the same processor: a list of all threads
// of the computer stopped that one for 16 ms.
#include "../server_process.hpp"
#include "../windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <TlHelp32.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <semaphore>
#include <string_view>
#include <thread>
#include <vtr/core/panic.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using load::windows::handle;

namespace {

// What this thread computes for it, in cycles, whatever else runs: the least of five times.
template <class Work>
ULONG64 cost_of(Work work) {
  ULONG64 least = ~ULONG64{0};
  for (int i = 0; i < 5; ++i) {
    ULONG64 before = 0;
    ULONG64 after = 0;
    ::QueryThreadCycleTime(::GetCurrentThread(), &before);
    work();
    ::QueryThreadCycleTime(::GetCurrentThread(), &after);
    least = std::min(least, after - before);
  }
  return least;
}

// A command line of Windows', which does what it is told and is ended with this.
class shell {
public:
  shell() {
    SECURITY_ATTRIBUTES passed_on{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE its_end = nullptr;
    HANDLE ours = nullptr;
    VTR_ASSERT(::CreatePipe(&its_end, &ours, &passed_on, 0));
    const handle input = load::windows::own(its_end);
    to_ = load::windows::own(ours);
    ::SetHandleInformation(ours, HANDLE_FLAG_INHERIT, 0);
    const handle nowhere =
        load::windows::own(::CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         &passed_on, OPEN_EXISTING, 0, nullptr));
    STARTUPINFOW how{};
    how.cb = sizeof how;
    how.dwFlags = STARTF_USESTDHANDLES;
    how.hStdInput = its_end;
    how.hStdOutput = how.hStdError = nowhere.get();
    std::array<wchar_t, 16> words{L"cmd.exe /d /q"};
    PROCESS_INFORMATION out{};
    VTR_ASSERT(::CreateProcessW(nullptr, words.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                nullptr, nullptr, &how, &out));
    its_ = load::windows::own(out.hProcess);
    ::CloseHandle(out.hThread);
    number_ = static_cast<int>(out.dwProcessId);
  }
  shell(const shell&) = delete;
  shell& operator=(const shell&) = delete;
  ~shell() { ::TerminateProcess(its_.get(), 0); }

  [[nodiscard]] int number() const { return number_; }
  void tell(std::string_view line) const {
    DWORD written = 0;
    ::WriteFile(to_.get(), line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
  }

private:
  handle to_;
  handle its_;
  int number_ = 0;
};

} // namespace

// It stands first: only a program's first question could be the slow one.
TEST_CASE("load: the pace of the clock is known before anybody asks for a time") {
  const auto before = std::chrono::steady_clock::now();
  CHECK(load::windows::time_of(1'000'000'000).ns > 0);
  CHECK(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(15));
}

TEST_CASE("load: a look at a server on Windows is no list of all that runs there") {
  const shell server;
  const auto its = load::server_process::named({server.number()});
  REQUIRE(its);
  const ULONG64 list =
      cost_of([] { (void)load::windows::own(::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)); });
  bool seen = true;
  const ULONG64 look = cost_of([&] { seen = seen && its->until_now() && its->holds(); });
  const ULONG64 own = cost_of([] { (void)load::server_process::this_one().until_now(); });
  CHECK(seen);
  CHECK(look * 4 < list);
  CHECK(own * 4 < list); // this program looks at itself in a long run
}

TEST_CASE("load: a thread that a server starts in a run is seen with its work") {
  const load::server_process own = load::server_process::this_one();
  const auto before = own.until_now();
  std::binary_semaphore worked{0};
  std::binary_semaphore looked{0};
  int number = 0;
  std::jthread late([&] {
    number = static_cast<int>(::GetCurrentThreadId());
    volatile unsigned turns = 0;
    while (turns < 20'000'000) {
      const unsigned now = turns;
      turns = now + 1;
    }
    worked.release();
    looked.acquire();
  });
  worked.acquire();
  const auto after = own.until_now();
  looked.release();
  REQUIRE(before);
  REQUIRE(after);
  CHECK(!before->threads.contains(number));
  REQUIRE(after->threads.contains(number));
  const load::server_work work = load::work_between(*before, *after);
  CHECK_EQ(work.busiest_one, number);
  CHECK(work.computed.ns >= after->threads.at(number).computed.ns);
}

TEST_CASE("load: a process that a server starts in a run is found by the look up after it") {
  const shell server;
  const auto its = load::server_process::named({server.number()});
  REQUIRE(its);
  CHECK(!its->look_up());
  CHECK_EQ(its->numbers().size(), 1u);
  server.tell("ping -n 20 127.0.0.1\r\n"); // a program that lasts, and ends by itself
  bool more = false;
  for (int i = 0; i < 100 && !more; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_EQ(its->numbers().size(), 1u);
    more = its->look_up();
  }
  CHECK(more);
  REQUIRE(its->numbers().size() == 2u);
  const auto both = its->until_now();
  REQUIRE(both);
  CHECK_EQ(both->processes.size(), 2u);
  CHECK(!its->look_up()); // the same ones
  for (const int each : its->numbers())
    if (each != server.number())
      ::TerminateProcess(
          load::windows::own(::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(each)))
              .get(),
          0);
}
