// A program on every core: its threads, the doors that one of them keeps and the event that it
// sleeps on, and how many cores this process may use.
#include <vtr/net/system_cores.hpp>

#include <algorithm>
#include <bit>
#include <cinttypes>
#include <cstdio>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace vtr::net {

namespace detail {

system_network::stream_type windows_cores::open(system_network& net, passed one) noexcept {
  if (net.port().attach(one.socket))
    return {net.port(), one.socket};
  drop(one);
  return {net.port(), iocp::no_socket};
}

std::expected<windows_cores::passed, io::error> windows_cores::door::accept() noexcept {
  const auto got = listener_.accept();
  if (!got)
    return std::unexpected(got.error());
  return passed{*got};
}

windows_cores::sleep::sleep()
    : event_(::CreateEventW(nullptr, FALSE, FALSE, nullptr)), timer_(nullptr) {
  if (event_ == nullptr)
    io::raise_failure(iocp::from_win32(::GetLastError()));
  timer_ = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                    TIMER_MODIFY_STATE | SYNCHRONIZE);
}
windows_cores::sleep::~sleep() {
  ::CloseHandle(event_);
  if (timer_ != nullptr)
    ::CloseHandle(timer_);
}
void windows_cores::sleep::ring() noexcept { ::SetEvent(event_); }

void windows_cores::sleep::wait(std::span<door* const> doors, std::span<watched>,
                                std::optional<time::duration> most) noexcept {
  for (door* one : doors) {
    if (one->announced_)
      continue;
    try {
      one->listener_.announce_by(event_);
      one->announced_ = true;
    } catch (const failure&) { // no memory for it now: the keeper looks for itself meanwhile
      constexpr time::duration soon = time::milliseconds(10);
      most = most ? std::min(*most, soon) : soon;
    }
  }
  if (!most) { // nothing to look at: no timer wakes a server that has nothing to do
    (void)::WaitForSingleObject(event_, INFINITE);
    return;
  }
  if (most->ns > 0 && timer_ != nullptr) {
    LARGE_INTEGER due; // from now on, in 100 ns, rounded up; it takes back what is left of the last
    due.QuadPart = -((most->ns - 1) / 100 + 1);
    const HANDLE either[] = {event_, timer_};
    if (::SetWaitableTimerEx(timer_, &due, 0, nullptr, nullptr, nullptr, 0) != 0) {
      (void)::WaitForMultipleObjects(2, either, FALSE, INFINITE);
      return;
    }
  }
  // Rounded up, or the keeper would turn without a pause in the last millisecond.
  constexpr std::int64_t longest = INFINITE - 1;
  constexpr std::int64_t per_ms = 1'000'000;
  (void)::WaitForSingleObject(
      event_,
      most->ns <= 0 ? 0 : static_cast<DWORD>(std::min((most->ns - 1) / per_ms + 1, longest)));
}

// Mirrored in hal/linux/net-linux/src/system_cores.cpp: change both.
void windows_cores::tell_still_runs(std::size_t core) noexcept {
  std::fprintf(stderr,
               "net::run_on_every_core: core %zu still runs, 5 s after the stop: its program waits "
               "for something that does not listen to net.core().stop() or net.ctrl_c()\n",
               core);
}
void windows_cores::tell_dropped(std::uint64_t count, const io::ipv6_endpoint& at) noexcept {
  std::fprintf(stderr,
               "net::run_on_every_core: %" PRIu64 " connection%s to port %u closed unanswered: the "
               "program stopped listening as they came\n",
               count, count == 1 ? "" : "s", unsigned{at.port()});
}

void run_threads(doors<windows_cores>& all, core_body body, void* with) {
  run_on_threads<std::thread>(all, body, with);
}

} // namespace detail

namespace {

// Whether a program that nobody has restricted has the processors of all groups: so it is where
// Windows knows sets of processors in several groups, from Windows 11 and Server 2022 on.
bool spans_groups() noexcept {
  const HMODULE kernel = ::GetModuleHandleW(L"kernel32.dll");
  return kernel != nullptr && ::GetProcAddress(kernel, "GetProcessDefaultCpuSetMasks") != nullptr;
}

// The processors that the process may use, by its affinity and its CPU sets.
std::size_t allowed_processors() noexcept {
  const std::size_t all = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  std::size_t count = all;
  DWORD_PTR mine = 0;
  DWORD_PTR groups = 0; // all of the group that the process is in
  // Both are 0 for a process with threads in several groups: nobody has restricted that one.
  if (::GetProcessAffinityMask(::GetCurrentProcess(), &mine, &groups) != 0 && mine != 0 &&
      (mine != groups || !spans_groups()))
    count = static_cast<std::size_t>(std::popcount(mine));
  ULONG sets = 0; // one for each processor; 0 when it has none of its own
  (void)::GetProcessDefaultCpuSets(::GetCurrentProcess(), nullptr, 0, &sets);
  return sets != 0 ? std::min<std::size_t>(count, sets) : count;
}

// The part of the computer's time that the process' job leaves it, in ten-thousandths. A share
// that only counts while others compute too is no limit.
std::uint32_t share_of_time() noexcept {
  constexpr std::uint32_t whole = 10'000;
  ::JOBOBJECT_CPU_RATE_CONTROL_INFORMATION rate{};
  if (::QueryInformationJobObject(nullptr, JobObjectCpuRateControlInformation, &rate, sizeof rate,
                                  nullptr) == 0 ||
      (rate.ControlFlags & JOB_OBJECT_CPU_RATE_CONTROL_ENABLE) == 0)
    return whole;
  if ((rate.ControlFlags & JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE) != 0)
    return rate.MaxRate;
  return (rate.ControlFlags & JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP) != 0 ? rate.CpuRate : whole;
}

} // namespace

std::size_t usable_cores() noexcept {
  return detail::cores_of(allowed_processors(), ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
                          share_of_time());
}

} // namespace vtr::net
