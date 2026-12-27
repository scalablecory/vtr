// In a program that `winvm.py link` makes for the Windows test machine, where the guard of every
// other Windows program of the tree stands (iocp_loopback_only.cpp): such a program may listen
// beyond its computer. So it says that first, and ends on any computer but that machine before a
// constructor or main has run. No CMake file names this one.
//
// COMPUTER and MAKER are the machine's name and its firmware's maker, from winvm.py: what
// guest/job.ps1 asks for too.
#include <Windows.h>

#pragma comment(lib, "advapi32")

namespace {
constexpr char what[] =
    "For vtr's Windows test machine alone: it may listen beyond its computer.\r\n";
constexpr char elsewhere[] = "This is another computer, so it ends before it has begun.\r\n";

template <DWORD Size>
void say(const char (&text)[Size]) {
  DWORD written = 0;
  ::WriteFile(::GetStdHandle(STD_OUTPUT_HANDLE), text, Size - 1, &written, nullptr);
}

bool on_the_test_machine() {
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1] = {};
  DWORD length = MAX_COMPUTERNAME_LENGTH + 1;
  if (!::GetComputerNameW(name, &length) || ::lstrcmpiW(name, COMPUTER) != 0)
    return false;
  wchar_t maker[64] = {};
  DWORD size = sizeof maker;
  return ::RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS",
                        L"SystemManufacturer", RRF_RT_REG_SZ, nullptr, maker,
                        &size) == ERROR_SUCCESS &&
         ::lstrcmpW(maker, MAKER) == 0;
}

int first() {
  say(what);
  if (!on_the_test_machine()) {
    say(elsewhere);
    ::ExitProcess(3);
  }
  return 0;
}
} // namespace

// The C runtime calls what is in these sections, in the order of their names, before the
// constructors, which are in .CRT$XC*.
#pragma section(".CRT$XIB", long, read)
extern "C" __declspec(allocate(".CRT$XIB")) int (*const vtr_only_here)() = &first;
