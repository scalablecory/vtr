#include "scratch_file.hpp"

#include <array>
#include <cstdio>
#include <vtr/core/panic.hpp>

#define NOMINMAX
#include <Windows.h>

namespace vtr::ioring::testing {

namespace {
unsigned next_number() {
  static unsigned number = 0;
  return ++number;
}
// The file opened as another program would.
struct opened {
  HANDLE file;
  explicit opened(const std::string& path)
      : file(::CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_ALWAYS, 0, nullptr)) {
    VTR_ASSERT(file != INVALID_HANDLE_VALUE);
  }
  opened(const opened&) = delete;
  opened& operator=(const opened&) = delete;
  ~opened() { ::CloseHandle(file); }
  void seek(std::uint64_t offset) const {
    LARGE_INTEGER to;
    to.QuadPart = static_cast<LONGLONG>(offset);
    VTR_ASSERT(::SetFilePointerEx(file, to, nullptr, FILE_BEGIN) != 0);
  }
};
} // namespace

scratch_file::scratch_file(std::uint64_t bytes) {
  std::array<char, MAX_PATH + 1> temporary{};
  VTR_ASSERT(::GetTempPathA(temporary.size(), temporary.data()) != 0);
  folder_ = std::string(temporary.data()) + "vtr-ioring-tests";
  ::CreateDirectoryA(folder_.c_str(), nullptr);
  path_ = folder_ + "\\" + std::to_string(::GetCurrentProcessId()) + "-" +
          std::to_string(next_number());
  resize(bytes);
}

scratch_file::~scratch_file() {
  ::DeleteFileA(path_.c_str());
  ::RemoveDirectoryA(folder_.c_str()); // the last one's succeeds
}

void scratch_file::resize(std::uint64_t bytes) {
  const opened f(path_);
  f.seek(bytes);
  VTR_ASSERT(::SetEndOfFile(f.file) != 0);
}

int scratch_file::byte_at(std::uint64_t offset) const {
  const opened f(path_);
  f.seek(offset);
  unsigned char byte = 0;
  DWORD got = 0;
  VTR_ASSERT(::ReadFile(f.file, &byte, 1, &got, nullptr) != 0);
  return got == 1 ? byte : -1;
}

void scratch_file::put(std::uint64_t offset, std::string_view bytes) {
  const opened f(path_);
  f.seek(offset);
  DWORD put = 0;
  VTR_ASSERT(::WriteFile(f.file, bytes.data(), static_cast<DWORD>(bytes.size()), &put, nullptr) !=
             0);
}

pipe::pipe() {
  std::array<char, 80> name{};
  std::snprintf(name.data(), name.size(), "\\\\.\\pipe\\vtr-ioring-test-%lu-%u",
                ::GetCurrentProcessId(), next_number());
  reader = ::CreateNamedPipeA(name.data(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
                              PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr);
  VTR_ASSERT(reader != INVALID_HANDLE_VALUE);
  writer_ = ::CreateFileA(name.data(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  VTR_ASSERT(writer_ != INVALID_HANDLE_VALUE);
}

pipe::~pipe() { ::CloseHandle(writer_); }

bool pipe::put(std::string_view bytes) {
  DWORD done = 0;
  return ::WriteFile(writer_, bytes.data(), static_cast<DWORD>(bytes.size()), &done, nullptr) != 0;
}

unsigned open_handles() {
  DWORD count = 0;
  VTR_ASSERT(::GetProcessHandleCount(::GetCurrentProcess(), &count) != 0);
  return count;
}

} // namespace vtr::ioring::testing
