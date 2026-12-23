// What the console output's tests write to: a pipe, read or not, in place of the console.
#pragma once

#include <cstdio>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/log/windows.hpp>
#include <vtr/testing/testing.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <fcntl.h>
#include <io.h>

namespace vtr::log::testing {

// An anonymous pipe. Windows gives it a few KiB, after which a write waits for a reader.
struct pipe {
  HANDLE read_end = nullptr;
  HANDLE write_end = nullptr;
  pipe() { REQUIRE(::CreatePipe(&read_end, &write_end, nullptr, 0) != 0); }
  pipe(const pipe&) = delete;
  pipe& operator=(const pipe&) = delete;
  ~pipe() {
    close_writer();
    ::CloseHandle(read_end);
  }
  void close_writer() {
    if (write_end != nullptr)
      ::CloseHandle(std::exchange(write_end, nullptr));
  }
};

// Reads a pipe to its end on a thread of its own.
class reader {
public:
  explicit reader(HANDLE from)
      : thread_([this, from] {
          char part[512];
          for (DWORD n = 0; ::ReadFile(from, part, sizeof part, &n, nullptr) != 0 && n != 0;)
            text_.append(part, n);
        }) {}
  // After the last write end is closed.
  std::string finish() {
    thread_.join();
    return std::move(text_);
  }

private:
  std::string text_;
  std::thread thread_;
};

inline std::vector<std::string_view> lines_of(std::string_view text) {
  std::vector<std::string_view> lines;
  while (!text.empty()) {
    const std::size_t end = text.find('\n');
    lines.push_back(text.substr(0, end));
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
  }
  return lines;
}

// "line 000042 .....\n", all of one length.
inline std::string numbered(int number) {
  char text[80];
  std::snprintf(text, sizeof text, "line %06d %s\n", number,
                "................................................");
  return text;
}

// Makes `to` this process's standard error, for the C runtime too.
inline void redirect_stderr(HANDLE to) {
  const int descriptor = ::_open_osfhandle(reinterpret_cast<std::intptr_t>(to), _O_BINARY);
  REQUIRE(::_dup2(descriptor, 2) == 0);
  ::SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(::_get_osfhandle(2)));
}

} // namespace vtr::log::testing
