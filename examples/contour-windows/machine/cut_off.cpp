// cut_off.exe: installs or removes Contour as contour.exe does, and ends itself at a step, as if it
// had been killed there. For the virtual machine of tools/winvm only: it does nothing elsewhere.
//
//   cut_off install 4     at the fifth step (install_step), before that is done
//   cut_off remove 4      the same on the way back
//   cut_off install 4 power   asks the host for the power to be cut there
#include "../contour_command.hpp"
#include "../contour_dll.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace fx = vtr::audio_effect;

namespace {
bool is_the_test_machine() {
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{};
  DWORD units = MAX_COMPUTERNAME_LENGTH + 1;
  return GetComputerNameW(name, &units) != 0 && std::wstring_view(name) == L"VTR-TEST";
}
// The host reads the machine's serial port, and stops the machine at once.
void wait_for_the_cut() {
  if (std::FILE* const port = std::fopen("\\\\.\\COM1", "w"); port != nullptr) {
    std::fputs("vtr: cut the power\r\n", port);
    std::fclose(port);
  }
  constexpr DWORD longer_than_the_host_takes_ms = 60'000;
  Sleep(longer_than_the_host_takes_ms);
}
} // namespace

int main(int count, char** given) {
  constexpr int cut = 9, came_to_its_end = 0, wrong = 1;
  if (count < 3 || !is_the_test_machine())
    return wrong;
  const auto last = static_cast<fx::install_step>(std::atoi(given[2]));
  const bool power = count > 3;
  const auto ends = [last, power](fx::install_step now) {
    if (now != last)
      return;
    if (power)
      wait_for_the_cut();
    TerminateProcess(GetCurrentProcess(), cut);
  };
  try {
    fx::installation its(fx::package_of<contour_effect>("0.1", contour_dll()));
    const auto all = fx::outputs();
    const auto at = std::ranges::find_if(all, &fx::output::is_default);
    if (at == all.end())
      return wrong;
    if (std::string_view(given[1]) == "install")
      (void)its.install(*at, ends);
    else
      its.remove(ends);
  } catch (const vtr::failure& e) {
    std::puts(e.what());
    return wrong;
  }
  return came_to_its_end;
}
