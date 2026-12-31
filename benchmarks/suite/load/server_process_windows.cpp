// What Windows tells of a server's processes: which of them listens, its threads, and where they
// may run. Of what Linux tells it does not know how long a thread stood in line for a processor,
// what a process that has ended had computed, and which datagrams were lost for want of room.
#include "server_process.hpp"
#include "windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>

#include <ws2tcpip.h>

#include <Windows.h>

#include <TlHelp32.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>

// Of ntdll.dll, which no header has: the thread of a process that comes after `last`, or its first.
// Under 0: there is no more. Unlike the lists of TlHelp32.h it looks at that process alone.
extern "C" NTSTATUS NTAPI NtGetNextThread(HANDLE process, HANDLE last, ACCESS_MASK access,
                                          ULONG attributes, ULONG flags, HANDLE* out);

namespace load {
namespace {

using windows::handle;

handle look_into(int process, DWORD how = PROCESS_QUERY_LIMITED_INFORMATION) {
  return windows::own(::OpenProcess(how, FALSE, static_cast<DWORD>(process)));
}
// Whether look_into(), which has just given this, was refused, and not told that nobody is there.
bool is_hidden(const handle& process) {
  return !process && ::GetLastError() != ERROR_INVALID_PARAMETER;
}
// As NtGetNextThread() has to be allowed to.
handle look_at_threads_of(int process) { return look_into(process, PROCESS_QUERY_INFORMATION); }
bool runs(const handle& process) {
  DWORD status = 0;
  return process && ::GetExitCodeProcess(process.get(), &status) && status == STILL_ACTIVE;
}

std::uint64_t number_of(const FILETIME& time) {
  return (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
}
// When it began, in steps of 100 ns since 1601; 0: it has ended, or is not to be looked into.
std::uint64_t start_of(const handle& process) {
  FILETIME began{};
  FILETIME ended{};
  FILETIME system{};
  FILETIME own{};
  return process && ::GetProcessTimes(process.get(), &began, &ended, &system, &own)
             ? number_of(began)
             : 0;
}

struct process_entry {
  int number;
  int parent;
  std::wstring program;
};
std::vector<process_entry> all_processes() {
  std::vector<process_entry> out;
  const handle list = windows::own(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
  PROCESSENTRY32W each{};
  each.dwSize = sizeof each;
  for (BOOL more = list && ::Process32FirstW(list.get(), &each); more;
       more = ::Process32NextW(list.get(), &each))
    out.push_back({static_cast<int>(each.th32ProcessID), static_cast<int>(each.th32ParentProcessID),
                   each.szExeFile});
  return out;
}

// These processes with their children and those of the children, and when each began. What starts
// this program may be the server itself, so it is none of a server's children: it counts when it
// is asked for, alone, and needs no list. The console that Windows gives a program is none of its
// work. Windows gives a number again, so a child is younger than its parent. One into which this
// program may not look is with them, with 0 for its beginning.
std::map<int, std::uint64_t> family_of(const std::vector<int>& processes) {
  const auto own = static_cast<int>(::GetCurrentProcessId());
  const std::vector<process_entry> all =
      processes == std::vector{own} ? std::vector<process_entry>() : all_processes();
  std::map<int, std::uint64_t> out;
  std::vector<int> next = processes;
  while (!next.empty()) {
    const int one = next.back();
    next.pop_back();
    const handle its = look_into(one);
    const bool hidden = is_hidden(its);
    const std::uint64_t began = start_of(its);
    if ((one == own && !std::ranges::contains(processes, one)) || !(hidden || runs(its)) ||
        !out.try_emplace(one, began).second || one == own)
      continue;
    for (const process_entry& each : all) {
      if (each.parent != one || each.number == one || each.program == L"conhost.exe")
        continue;
      const handle child = look_into(each.number);
      if (is_hidden(child) || start_of(child) >= std::max(began, std::uint64_t{1}))
        next.push_back(each.number);
    }
  }
  return out;
}
// Those of them that have not ended. One that Windows does not let this program see is with them.
std::set<int> still_there(const std::map<int, std::uint64_t>& family) {
  std::set<int> out;
  for (const auto& [number, began] : family) {
    const handle its = look_into(number);
    if (is_hidden(its) || (runs(its) && start_of(its) == began))
      out.insert(number);
  }
  return out;
}
bool all_run(const std::vector<int>& processes, const std::set<int>& family) {
  return std::ranges::all_of(processes, [&](int each) { return family.contains(each); });
}

struct thread_entry {
  int number;
  int process;
  handle its;
  std::uint64_t began;
};
// The threads of these processes, the first one of each process before its others. Nothing: Windows
// did not tell all of them, or a process has just ended.
std::optional<std::vector<thread_entry>> threads_of(const std::set<int>& family) {
  constexpr auto no_more = static_cast<NTSTATUS>(0x8000001A); // STATUS_NO_MORE_ENTRIES
  std::vector<thread_entry> out;
  for (const int process : family) {
    const handle its = look_at_threads_of(process);
    HANDLE next = nullptr; // each is open until the one after it is found
    while (true) {
      const NTSTATUS answer =
          ::NtGetNextThread(its.get(), next, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &next);
      if (answer == no_more)
        break;
      if (answer < 0)
        return std::nullopt;
      FILETIME began{};
      FILETIME ended{};
      FILETIME system{};
      FILETIME own{};
      ::GetThreadTimes(next, &began, &ended, &system, &own);
      out.push_back(
          {static_cast<int>(::GetThreadId(next)), process, windows::own(next), number_of(began)});
    }
  }
  std::ranges::sort(out, [](const thread_entry& a, const thread_entry& b) {
    return std::pair(a.process, a.began) < std::pair(b.process, b.began);
  });
  return out;
}

// What these processes computed. Nothing, as threads_of(): a part of it would be told as all.
std::optional<server_times> times_of(const std::set<int>& family) {
  server_times all;
  for (const int each : family) {
    ULONG64 cycles = 0;
    if (const handle its = look_into(each); !its || !::QueryProcessCycleTime(its.get(), &cycles))
      return std::nullopt;
    all.processes[each] = {windows::time_of(cycles), {}};
  }
  all.at_ns = std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1);
  const auto threads = threads_of(family);
  if (!threads)
    return std::nullopt;
  for (const thread_entry& each : *threads) {
    ULONG64 cycles = 0;
    if (!::QueryThreadCycleTime(each.its.get(), &cycles))
      return std::nullopt;
    all.threads[each.number] = {windows::time_of(cycles), {}};
  }
  return all;
}
std::optional<holding> held_by(const std::set<int>& family) {
  holding out;
  for (const int each : family) {
    const handle its = look_into(each);
    PROCESS_MEMORY_COUNTERS_EX memory{};
    DWORD open = 0;
    if (!its ||
        !::K32GetProcessMemoryInfo(its.get(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                   sizeof memory) ||
        !::GetProcessHandleCount(its.get(), &open))
      return std::nullopt;
    // What Windows has promised it, in memory or not, also where it has not written yet.
    out.memory += memory.PrivateUsage;
    out.files += open;
  }
  return out;
}
// What `look` says of a family of which these processes run. A child may end while it looks: so it
// looks again, without that one.
template <class Look>
auto ask(const std::vector<int>& processes, const std::map<int, std::uint64_t>& all, Look look)
    -> decltype(look(std::set<int>())) {
  for (int tries = 3; tries != 0; --tries) {
    const std::set<int> family = still_there(all);
    if (!all_run(processes, family))
      break;
    if (auto out = look(family))
      return out;
  }
  return std::nullopt;
}

// The processors on which a thread may run. A job object's limit is in it.
processor_set allowed(const thread_entry& thread) {
  GROUP_AFFINITY its{};
  processor_set out;
  if (::GetThreadGroupAffinity(thread.its.get(), &its))
    for (std::size_t i = 0; i < 64; ++i)
      if (const std::size_t at = std::size_t{its.Group} * 64 + i; at < out.size())
        out[at] = ((its.Mask >> i) & 1) != 0;
  return out;
}

// One of the four lists of sockets with their processes, as `Table` has it.
template <class Table, class Ask>
std::vector<std::uint32_t> list_by(Ask ask) {
  std::vector<std::uint32_t> room(4'096);
  for (;;) {
    auto size = static_cast<ULONG>(room.size() * sizeof(std::uint32_t));
    const ULONG said = ask(room.data(), &size);
    if (said == NO_ERROR)
      return room;
    if (said != ERROR_INSUFFICIENT_BUFFER)
      return std::vector<std::uint32_t>(sizeof(Table) / sizeof(std::uint32_t) + 1); // none in it
    room.resize(size / sizeof(std::uint32_t) + 1'024); // more come meanwhile
  }
}

struct listener {
  vtr::io::ipv6_endpoint bound;
  int process;
};
template <class Row>
vtr::io::ipv6_endpoint address_in(const Row& row) {
  const std::uint16_t port = ::ntohs(static_cast<u_short>(row.dwLocalPort));
  if constexpr (requires { row.dwLocalAddr; }) {
    std::array<std::uint8_t, 4> its{};
    std::memcpy(its.data(), &row.dwLocalAddr, its.size());
    return vtr::io::ipv6_endpoint(vtr::io::ipv4_endpoint(
        vtr::io::ipv4_address::from_octets(its[0], its[1], its[2], its[3]), port));
  } else {
    std::array<std::uint8_t, 16> its{};
    std::memcpy(its.data(), &row.ucLocalAddr, its.size());
    return vtr::io::ipv6_endpoint(vtr::io::ipv6_address{its}, port);
  }
}
template <class Table, class Ask>
void add_listeners(std::vector<listener>& out, Ask ask) {
  const std::vector<std::uint32_t> room = list_by<Table>(ask);
  const auto* const table = reinterpret_cast<const Table*>(room.data());
  for (DWORD i = 0; i < table->dwNumEntries; ++i)
    out.push_back({address_in(table->table[i]), static_cast<int>(table->table[i].dwOwningPid)});
}
std::vector<listener> all_listeners(port_kind kind) {
  std::vector<listener> out;
  const auto by_tcp = [](ULONG family) {
    return [family](void* room, ULONG* size) {
      return ::GetExtendedTcpTable(room, size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
    };
  };
  const auto by_udp = [](ULONG family) {
    return [family](void* room, ULONG* size) {
      return ::GetExtendedUdpTable(room, size, FALSE, family, UDP_TABLE_OWNER_PID, 0);
    };
  };
  if (kind == port_kind::tcp) {
    add_listeners<MIB_TCPTABLE_OWNER_PID>(out, by_tcp(AF_INET));
    add_listeners<MIB_TCP6TABLE_OWNER_PID>(out, by_tcp(AF_INET6));
  } else {
    add_listeners<MIB_UDPTABLE_OWNER_PID>(out, by_udp(AF_INET));
    add_listeners<MIB_UDP6TABLE_OWNER_PID>(out, by_udp(AF_INET6));
  }
  return out;
}

// Those that Windows gives a connection to `at`: of the very address, else of all of its family,
// else of all of both.
std::set<int> listening_programs(const vtr::io::ipv6_endpoint& at, port_kind kind) {
  std::array<std::set<int>, 3> found;
  const vtr::io::ipv6_address all_v4 = vtr::io::ipv6_address::mapped(vtr::io::ipv4_address::any());
  for (const listener& each : all_listeners(kind)) {
    if (each.bound.port() != at.port())
      continue;
    if (each.bound.address() == at.address())
      found[0].insert(each.process);
    else if (at.is_v4() && each.bound.address() == all_v4)
      found[1].insert(each.process);
    else if (each.bound.address().is_any())
      found[2].insert(each.process);
  }
  for (std::set<int>& each : found)
    if (!each.empty())
      return std::move(each);
  return {};
}

std::string file_name(const std::string& path) { return path.substr(path.rfind('\\') + 1); }

std::optional<look_from_wsl> look_there(windows::wsl_script& script) {
  const std::optional<std::string> said = script.ask();
  return said ? read_look(*said) : std::nullopt;
}

} // namespace

std::string text_of(const std::string& path) {
  std::ifstream in(std::filesystem::path(windows::wide(path)), std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

datagram_losses losses_until_now(std::uint16_t) { return {}; }
bool lines_are_told() noexcept { return false; }

std::expected<server_process, std::string> server_process::behind(const vtr::io::ipv6_endpoint& at,
                                                                  port_kind kind) {
  const std::string port = std::to_string(at.port());
  server_process out;
  for (const int each : listening_programs(at, kind)) {
    const std::string program = file_name(windows::program_of(each));
    if (program == "wslrelay.exe")
      return std::unexpected("the server on port " + port +
                             " runs in WSL, so nobody here knows how much it computes");
    if (program.empty() || !look_at_threads_of(each))
      ++out.hidden_;
    else
      out.processes_.push_back(each);
  }
  if (out.processes_.empty())
    return std::unexpected(out.hidden_ == 0
                               ? "no program of Windows listens on port " + port +
                                     ", so nobody knows how much its server computes. It may run "
                                     "in a virtual machine or in WSL"
                               : "the server on port " + port +
                                     " belongs to another user, so this program cannot see how "
                                     "much it computes. Start both as the same user");
  out.call_it_by_its_processes();
  return out;
}

std::optional<server_process> server_process::at_all(std::span<const std::uint16_t> ports) {
  std::vector<std::string> command = {"python3", VTR_SUITE_LOOKS};
  for (const std::uint16_t each : ports)
    command.push_back(std::to_string(each));
  server_process out;
  out.in_wsl_ = std::make_shared<windows::wsl_script>(command);
  out.name_ = "programs in WSL";
  if (!out.in_wsl_->ready())
    return std::nullopt;
  return out;
}

std::expected<server_process, std::string> server_process::named(std::vector<int> numbers) {
  for (const int each : numbers)
    if (!runs(look_at_threads_of(each)))
      return std::unexpected("there is no process " + std::to_string(each) +
                             " that this program can look into");
  server_process out;
  out.processes_ = std::move(numbers);
  out.call_it_by_its_processes();
  return out;
}

server_process server_process::this_one() {
  server_process out;
  out.processes_.push_back(static_cast<int>(::GetCurrentProcessId()));
  out.call_it_by_its_processes();
  return out;
}

processor_set server_process::given() const {
  processor_set out;
  if (in_wsl_) {
    if (const auto seen = look_there(*in_wsl_))
      for (const processor_set& each : seen->first)
        out |= each;
    return out;
  }
  int last = 0;
  const auto threads = threads_of({processes_.begin(), processes_.end()});
  if (!threads)
    return out;
  for (const thread_entry& each : *threads)
    if (std::exchange(last, each.process) != each.process) // the first of a process
      out |= allowed(each);
  return out;
}

std::vector<std::string> server_process::arguments() const {
  const handle its = look_into(processes_.front());
  std::vector<std::byte> room(65'536 + sizeof(UNICODE_STRING));
  PROCESSINFOCLASS command_line{};
  constexpr int its_number = 60; // ProcessCommandLineInformation, which the header does not have
  std::memcpy(&command_line, &its_number, sizeof command_line);
  if (!its || ::NtQueryInformationProcess(its.get(), command_line, room.data(),
                                          static_cast<ULONG>(room.size()), nullptr) < 0)
    return {};
  UNICODE_STRING text{};
  std::memcpy(&text, room.data(), sizeof text);
  const std::wstring line(text.Buffer, text.Length / sizeof(wchar_t));
  int count = 0;
  wchar_t** const words = line.empty() ? nullptr : ::CommandLineToArgvW(line.c_str(), &count);
  if (words == nullptr)
    return {};
  std::vector<std::string> out;
  for (int i = 0; i < count; ++i)
    out.push_back(i == 0 ? windows::program_of(processes_.front()) : windows::narrow(words[i]));
  ::LocalFree(static_cast<void*>(words));
  std::array<wchar_t, MAX_PATH> home{};
  ::GetEnvironmentVariableW(L"USERPROFILE", home.data(), static_cast<DWORD>(home.size()));
  return arguments_to_keep(out, windows::narrow(home.data()));
}

std::string server_process::start() const {
  const std::uint64_t began = start_of(look_into(processes_.front()));
  if (began == 0)
    return "";
  FILETIME file{static_cast<DWORD>(began), static_cast<DWORD>(began >> 32)};
  SYSTEMTIME utc{};
  ::FileTimeToSystemTime(&file, &utc);
  std::array<char, 80> text{};
  std::snprintf(text.data(), text.size(), "%d, %04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                processes_.front(), utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute,
                utc.wSecond, utc.wMilliseconds);
  return text.data();
}

void server_process::call_it_by_its_processes() {
  look_up();
  const std::size_t all = std::max(family_.size(), processes_.size());
  name_ = file_name(windows::program_of(processes_.front())) +
          (all == 1 ? " (process " + std::to_string(processes_.front()) + ")"
                    : " (" + std::to_string(all) + " processes)");
}

bool server_process::look_up() const {
  if (in_wsl_)
    return false;
  const auto before = std::exchange(family_, family_of(processes_));
  return family_ != before;
}

std::vector<int> server_process::numbers() const {
  const std::set<int> family = still_there(family_);
  return {family.begin(), family.end()};
}

std::optional<server_times> server_process::until_now() const {
  if (in_wsl_) {
    auto seen = look_there(*in_wsl_);
    return seen ? std::optional(std::move(seen->times)) : std::nullopt;
  }
  return ask(processes_, family_, times_of);
}

std::optional<holding> server_process::holds() const {
  if (in_wsl_) {
    const auto seen = look_there(*in_wsl_);
    return seen ? std::optional(seen->holds) : std::nullopt;
  }
  return ask(processes_, family_, held_by);
}

void server_process::join(const server_process& other) {
  processes_.insert(processes_.end(), other.processes_.begin(), other.processes_.end());
  family_.insert(other.family_.begin(), other.family_.end());
}

allowance server_process::processors() const {
  if (in_wsl_) {
    const auto seen = look_there(*in_wsl_);
    return seen ? allowance_of(seen->first, seen->others) : allowance{};
  }
  std::vector<processor_set> first;
  std::vector<processor_set> others;
  int last = 0;
  const auto threads = ask(processes_, family_, threads_of);
  if (!threads)
    return {};
  for (const thread_entry& each : *threads)
    (std::exchange(last, each.process) != each.process ? first : others).push_back(allowed(each));
  return allowance_of(first, others);
}

} // namespace load
