// The file lies in WSL, beside the databases.
#include "cold.hpp"
#include "windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <stdexcept>

namespace load {

cold_file::cold_file(const std::string& name) {
  const script_answer there = windows::ask_wsl({"wslpath", "-w", name});
  if (there.good) {
    const windows::handle file =
        windows::own(::CreateFileW(windows::wide(there.text).c_str(), GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr));
    LARGE_INTEGER size{};
    if (file && ::GetFileSizeEx(file.get(), &size) && size.QuadPart == sizeof(cold_line)) {
      const windows::handle all =
          windows::own(::CreateFileMappingW(file.get(), nullptr, PAGE_READWRITE, 0, 0, nullptr));
      if (all) // the mapping stays when both are closed
        line_ = static_cast<cold_line*>(
            ::MapViewOfFile(all.get(), FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(cold_line)));
    }
  }
  if (line_ == nullptr)
    throw std::runtime_error(
        "the file with the shop's next session, " + name + ", cannot be used (Windows' error " +
        std::to_string(::GetLastError()) + "): start benchmarks/suite/database.py again");
}

cold_file::~cold_file() { ::UnmapViewOfFile(line_); }

} // namespace load
