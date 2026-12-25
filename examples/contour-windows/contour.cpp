// contour.exe: the knobs of Contour from a command line (README.md). It installs nothing.
#include "contour_command.hpp"

#include <algorithm>
#include <cstdio>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
namespace fx = vtr::audio_effect;

struct this_computer final : contour_command::computer {
  std::vector<fx::output> outputs() override { return fx::outputs(); }
  bool installed() override { return fx::installed<contour_effect>(); }
  fx::settings<contour_effect> open(const fx::output& of) override {
    return fx::settings<contour_effect>(of);
  }
};

std::string utf8(const wchar_t* word) {
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, word, -1, nullptr, 0, nullptr, nullptr);
  std::string made(static_cast<std::size_t>(std::max(bytes, 1)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, word, -1, made.data(), bytes, nullptr, nullptr);
  made.pop_back(); // the zero at its end
  return made;
}

// A console takes UTF-16, whatever its code page; a file and a pipe get UTF-8.
void print(const std::string& text) {
  const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  DWORD mode = 0;
  if (GetConsoleMode(out, &mode) == 0) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    return;
  }
  std::wstring wide(text.size(), L'\0'); // never longer than its UTF-8
  const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                        wide.data(), static_cast<int>(wide.size()));
  WriteConsoleW(out, wide.data(), static_cast<DWORD>(units), &mode, nullptr);
}
} // namespace

int wmain(int count, wchar_t** given) {
  std::vector<std::string> kept;
  for (int i = 1; i < count; ++i)
    kept.push_back(utf8(given[i]));
  const std::vector<std::string_view> words(kept.begin(), kept.end());
  this_computer here;
  const contour_command::answer got = contour_command::run(words, here);
  print(got.text);
  return got.status;
}
