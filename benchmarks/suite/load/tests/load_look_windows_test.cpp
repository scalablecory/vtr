// What a look at a server's processes and threads takes on Windows, and what it finds. The looks
// are made while another thread makes the load, maybe on the same processor: a list of all threads
// of the computer stopped that one for 16 ms.
#include "../server_process.hpp"
#include "../system.hpp"
#include "../windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <TlHelp32.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <semaphore>
#include <string_view>
#include <thread>
#include <vector>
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
// The one that it started.
handle child_of(const shell& server, const load::server_process& its, DWORD rights) {
  for (const int each : its.numbers())
    if (each != server.number())
      return load::windows::own(::OpenProcess(rights, FALSE, static_cast<DWORD>(each)));
  return nullptr;
}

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
  const handle child = child_of(server, *its, PROCESS_TERMINATE | SYNCHRONIZE);
  ::TerminateProcess(child.get(), 0);
  CHECK_EQ(::WaitForSingleObject(child.get(), 5000), WAIT_OBJECT_0);
  const auto without = its->until_now(); // the server goes on, and this work is not told as all
  REQUIRE(without);
  CHECK_EQ(without->processes.size(), 1u);
  CHECK(its->look_up()); // since that one ended
  CHECK(!its->look_up());
}

TEST_CASE("load: of a server with a process that is hidden from this program nothing is told") {
  // Nobody may ask it anything; or all may ask what it computed, and not which threads it has.
  for (const wchar_t* const allowed : {L"D:", L"D:(A;;0x1000;;;WD)"}) {
    const shell server;
    const auto its = load::server_process::named({server.number()});
    REQUIRE(its);
    server.tell("ping -n 20 127.0.0.1\r\n");
    for (int i = 0; i < 100 && !its->look_up(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    REQUIRE(its->numbers().size() == 2u);
    CHECK(its->until_now().has_value());
    const handle child = child_of(server, *its, PROCESS_TERMINATE | WRITE_DAC);
    PSECURITY_DESCRIPTOR rights = nullptr;
    REQUIRE(::ConvertStringSecurityDescriptorToSecurityDescriptorW(allowed, SDDL_REVISION_1,
                                                                   &rights, nullptr) != 0);
    CHECK(::SetKernelObjectSecurity(child.get(), DACL_SECURITY_INFORMATION, rights) != 0);
    ::LocalFree(rights);
    CHECK(!its->until_now().has_value());
    CHECK_EQ(its->processors().all, 0u);
    its->look_up(); // it is one of them all the same
    CHECK_EQ(its->numbers().size(), 2u);
    CHECK(!its->until_now().has_value());
    ::TerminateProcess(child.get(), 0);
  }
}

TEST_CASE("load: Windows says of each processor how long it has worked for devices") {
  const auto before = load::time_for_devices();
  const auto from = std::chrono::steady_clock::now();
  CHECK_EQ(before.size(), std::size_t{::GetActiveProcessorCount(0)});
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  const auto after = load::time_for_devices();
  const auto most = std::chrono::steady_clock::now() - from + std::chrono::milliseconds(50);
  REQUIRE(after.size() == before.size());
  std::int64_t all = 0;
  for (std::size_t i = 0; i < after.size(); ++i) {
    const std::int64_t ns = after[i].ns - before[i].ns;
    CHECK(ns >= 0);
    CHECK(ns <= std::chrono::nanoseconds(most).count());
    all += after[i].ns;
  }
  CHECK(all > 0); // the clock alone interrupts them
  // As Win32_PerfRawData_PerfOS_Processor has it: PercentDPCTime + PercentInterruptTime.
  std::printf("processor 0 has worked for devices for %lld steps of 100 ns\n",
              static_cast<long long>(after[0].ns / 100));
}

TEST_CASE("load: a look at a server with 100 threads computes for less than a millisecond") {
  std::binary_semaphore ends{0};
  std::vector<std::jthread> threads;
  for (int i = 0; i < 100; ++i)
    threads.emplace_back([&] {
      ends.acquire();
      ends.release();
    });
  const load::server_process own = load::server_process::this_one();
  std::size_t seen = 0;
  const auto cost = load::windows::time_of(cost_of([&] {
    const auto now = own.until_now();
    seen = now && own.holds() ? now->threads.size() : 0;
  }));
  ends.release();
  CHECK(seen > 100);
  CHECK(cost.ns < 1'000'000);
  std::printf("a look at %zu threads: %lld ns\n", seen, static_cast<long long>(cost.ns));
}
