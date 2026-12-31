#include "system.hpp"
#include "windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>

#include <ws2tcpip.h>

#include <Windows.h>

#include <iphlpapi.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <vector>

namespace load {
namespace {

// Windows' own choice of ports for connections from here, unless somebody changed it.
constexpr std::size_t first_port = 49'152;
constexpr std::size_t last_port = 65'535;
using port_set = std::bitset<last_port + 1>;

template <class Table>
void add_ports(ULONG family, port_set& out) {
  std::vector<std::uint32_t> room(16'384);
  for (;;) {
    auto size = static_cast<ULONG>(room.size() * sizeof(std::uint32_t));
    const ULONG said =
        ::GetExtendedTcpTable(room.data(), &size, FALSE, family, TCP_TABLE_BASIC_ALL, 0);
    if (said == ERROR_INSUFFICIENT_BUFFER) {
      room.resize(size / sizeof(std::uint32_t) + 4'096); // more come meanwhile
      continue;
    }
    if (said != NO_ERROR)
      return;
    const auto* const table = reinterpret_cast<const Table*>(room.data());
    for (DWORD i = 0; i < table->dwNumEntries; ++i)
      out.set(::ntohs(static_cast<u_short>(table->table[i].dwLocalPort)));
    return;
  }
}

} // namespace

std::size_t processors() noexcept {
  DWORD_PTR mine = 0;
  DWORD_PTR all = 0;
  if (!::GetProcessAffinityMask(::GetCurrentProcess(), &mine, &all) || mine == 0)
    return 1;
  return static_cast<std::size_t>(__builtin_popcountll(mine));
}

most_connections make_room() noexcept {
  // A connection that was closed keeps its port for two minutes, and the browser of whoever sits
  // here takes its own from the same ones.
  constexpr std::size_t for_the_others = 4'096;
  constexpr std::size_t handles = 1 << 24; // that a process can have
  port_set used;
  try {
    add_ports<MIB_TCPTABLE>(AF_INET, used);
    add_ports<MIB_TCP6TABLE>(AF_INET6, used);
  } catch (const std::bad_alloc&) {
    return {handles, 1};
  }
  std::size_t free = 0;
  for (std::size_t port = first_port; port <= last_port; ++port)
    free += used[port] ? 0 : 1;
  return {handles, free > for_the_others ? free - for_the_others : 1};
}

thread_use thread_until_now() {
  ULONG64 cycles = 0;
  ::QueryThreadCycleTime(::GetCurrentThread(), &cycles);
  return {windows::time_of(cycles), {}};
}

void wake_on_time() noexcept {} // the port that it waits at has a timer that is exact (iocp)

// It takes no rights. Microsoft documents the call, this class and that it answers with one such
// structure for each processor, in steps of 100 ns; also that all of it may change. Not documented:
// that Reserved1 is the time in deferred procedure calls and the time in interrupts, in this order
// (Windows' own header for drivers calls them DpcTime and InterruptTime), and that a program in one
// group of processors hears of those alone, which are 64 at most. When its size is not that of
// whole structures, this is another Windows than the one that we know, and nothing is said.
std::vector<vtr::time::duration> time_for_devices() {
  std::array<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION, 64> all{};
  ULONG size = 0;
  if (::NtQuerySystemInformation(SystemProcessorPerformanceInformation, all.data(), sizeof all,
                                 &size) < 0 ||
      size % sizeof all[0] != 0)
    return {};
  std::vector<vtr::time::duration> out;
  for (std::size_t i = 0; i < size / sizeof all[0]; ++i)
    out.push_back(vtr::time::nanoseconds(
        100 * (all[i].Reserved1[0].QuadPart + all[i].Reserved1[1].QuadPart)));
  return out;
}

void hold_more(std::intptr_t socket) noexcept {
  constexpr int bytes = 4 << 20;
  (void)::setsockopt(static_cast<SOCKET>(socket), SOL_SOCKET, SO_RCVBUF,
                     reinterpret_cast<const char*>(&bytes), sizeof bytes);
}

std::uint64_t dropped_by(std::intptr_t) noexcept { return 0; } // Windows does not tell

} // namespace load
