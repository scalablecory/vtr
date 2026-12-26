// contour.exe: installs Contour on an output of Windows, turns its knobs from a command line, and
// removes it (README.md).
#include "contour_command.hpp"
#include "contour_dll.hpp"
#include "elevation.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
namespace fx = vtr::audio_effect;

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
    std::fflush(stdout); // while an installation goes on
    return;
  }
  std::wstring wide(text.size(), L'\0'); // never longer than its UTF-8
  const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                        wide.data(), static_cast<int>(wide.size()));
  WriteConsoleW(out, wide.data(), static_cast<DWORD>(units), &mode, nullptr);
}

struct this_computer final : contour_command::computer {
  std::vector<fx::output> outputs() override { return fx::outputs(); }
  bool installed() override { return fx::installed<contour_effect>(); }
  fx::settings<contour_effect> open(const fx::output& of) override {
    return fx::settings<contour_effect>(of);
  }

  bool may() override { return fx::installation::may(); }
  bool is_there() override { return its.is_there(); }
  fx::install_look look(const fx::output& at) override { return its.look(at); }
  fx::install_end install(const fx::output& at, const fx::install_progress& progress) override {
    return its.install(at, progress);
  }
  void remove(const fx::install_progress& progress) override { its.remove(progress); }
  contour_command::trouble last_trouble() override {
    return {
        .step = its.failed_at(), .code = its.windows_code(), .wants_restart = its.wants_restart()};
  }

  void say(const std::string& text) override {
    if (for_other)
      for_other->say(text);
    else
      print(text);
  }
  bool says_yes() override {
    wchar_t line[16]{};
    if (std::fgetws(line, static_cast<int>(std::size(line)), stdin) == nullptr)
      return false; // nobody is there
    const std::wstring_view word(line, wcscspn(line, L"\r\n"));
    return word == L"y" || word == L"Y" || word == L"yes" || word == L"Yes" || word == L"YES";
  }
  contour_command::answer as_administrator(const std::vector<std::string>& words) override {
    const int status = elevation::run_again(words, print);
    if (status < 0)
      return {1, "Nothing was changed: Windows did not get an administrator's permission.\n"};
    return {status, ""};
  }

  fx::installation its{fx::package_of<contour_effect>("0.1", contour_dll())};
  std::unique_ptr<elevation::speaker> for_other; // in the program that has the rights
};
} // namespace

int wmain(int count, wchar_t** given) {
  elevation::start_safely(fx::installation::may());
  std::vector<std::string> kept;
  for (int i = 1; i < count; ++i)
    kept.push_back(utf8(given[i]));
  this_computer here;
  if (kept.size() >= 3 && kept[0] == elevation::for_word) {
    here.for_other = std::make_unique<elevation::speaker>(kept[1], kept[2]);
    kept.erase(kept.begin(), kept.begin() + 3);
  }
  const std::vector<std::string_view> words(kept.begin(), kept.end());
  const contour_command::answer got = contour_command::run(words, here);
  here.say(got.text);
  // Started from Windows' settings or by a double click, its window would go with the answer.
  DWORD processes[2], mode = 0;
  if (!here.for_other && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0 &&
      GetConsoleProcessList(processes, 2) == 1) {
    print("\nPress Enter to close this window. ");
    (void)std::getwchar();
  }
  return got.status;
}
