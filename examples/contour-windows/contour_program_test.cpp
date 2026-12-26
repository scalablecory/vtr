// contour.exe, the finished file: the DLL that it carries, and what it lets Windows load before
// its first line runs, since it may run with an administrator's rights from a folder that any
// program can write to.
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
// The file as Windows would lay it out in memory, without running any of it.
struct image {
  explicit image(const char* path)
      : is(LoadLibraryExA(path, nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE)),
        // Windows marks such a handle in its lowest bits.
        at(reinterpret_cast<const std::byte*>(reinterpret_cast<ULONG_PTR>(is) & ~ULONG_PTR{3})) {}
  ~image() { FreeLibrary(is); }
  image(const image&) = delete;

  template <class T>
  const T* as(DWORD offset) const {
    return reinterpret_cast<const T*>(at + offset);
  }
  const IMAGE_NT_HEADERS64* head() const {
    return as<IMAGE_NT_HEADERS64>(static_cast<DWORD>(as<IMAGE_DOS_HEADER>(0)->e_lfanew));
  }
  HMODULE is;
  const std::byte* at;
};

std::vector<std::string> loaded_at_the_start(const image& of) {
  const auto& where = of.head()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  std::vector<std::string> names;
  for (auto* each = of.as<IMAGE_IMPORT_DESCRIPTOR>(where.VirtualAddress); each->Name != 0; ++each) {
    std::string name = of.as<char>(each->Name);
    std::ranges::transform(name, name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    names.push_back(name);
  }
  std::ranges::sort(names);
  return names;
}
} // namespace

TEST_CASE("contour.exe: it carries contour_effect.dll as that was built last") {
  const auto bytes_of = [](const char* path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const std::string program = bytes_of("contour.exe"), dll = bytes_of("contour_effect.dll");
  REQUIRE(dll.size() > 100000);
  CHECK(program.find(dll) != std::string::npos);
}

TEST_CASE("contour.exe: at its start Windows loads nothing for it that it could find elsewhere") {
  const image program("contour.exe");
  REQUIRE(program.is != nullptr);
  // Of these, and of what they need, Windows takes its own without a search ("KnownDLLs"). Any
  // other is to be loaded later (/DELAYLOAD in CMakeLists.txt), or tried in the virtual machine
  // with a planted file for each name of System32.
  CHECK(loaded_at_the_start(program) ==
        std::vector<std::string>{"advapi32.dll", "kernel32.dll", "ole32.dll"});
  // Those from System32, and the manifest that makes Windows ignore a folder contour.exe.local.
  const auto& where =
      program.head()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
  CHECK_EQ(program.as<IMAGE_LOAD_CONFIG_DIRECTORY64>(where.VirtualAddress)->DependentLoadFlags,
           LOAD_LIBRARY_SEARCH_SYSTEM32);
  CHECK(FindResourceA(program.is, MAKEINTRESOURCEA(1), MAKEINTRESOURCEA(24)) != nullptr);
}
