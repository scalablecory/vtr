#include "computer.hpp"
#include "system.hpp"
#include "windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <array>
#include <string>

namespace load {
namespace {

std::string word_of(const wchar_t* key, const wchar_t* name) {
  std::array<wchar_t, 256> text{};
  auto size = static_cast<DWORD>(sizeof text);
  if (::RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, text.data(), &size) !=
      ERROR_SUCCESS)
    return "";
  std::string out = windows::narrow(text.data());
  while (out.ends_with(' ')) // a processor fills its name up with them
    out.pop_back();
  return out;
}

} // namespace

computer about_this_computer() {
  computer out;
  out.processor =
      word_of(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
  out.processors = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  constexpr const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
  out.system =
      "Windows " + word_of(key, L"DisplayVersion") + " build " + word_of(key, L"CurrentBuild");
  // Windows keeps no such count: over a fifth of a second, how many processors were not idle.
  const auto idle_and_all = [] {
    std::array<FILETIME, 3> each{};
    ::GetSystemTimes(&each[0], &each[1], &each[2]);
    const auto ticks = [](const FILETIME& one) {
      return (std::uint64_t{one.dwHighDateTime} << 32) | one.dwLowDateTime;
    };
    return std::array{ticks(each[0]), ticks(each[1]) + ticks(each[2])}; // the system's has the idle
  };
  const auto before = idle_and_all();
  ::Sleep(200);
  const auto after = idle_and_all();
  if (const std::uint64_t all = after[1] - before[1]; all != 0)
    out.load_before = static_cast<double>(out.processors) *
                      (1 - static_cast<double>(after[0] - before[0]) / static_cast<double>(all));
  out.for_the_tool = processors();
  return out;
}

} // namespace load
