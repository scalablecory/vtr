// The program for the evening: a double-click opens a window that says what to do. It plays and
// records through this computer's sound card, but only after a "yes" that somebody types.
//
// ONLY THE PERSON WHOSE COMPUTER IT IS STARTS IT. No test, tool or agent does, whatever the
// arguments: even the names of the devices are a look at the computer. The order of the evening is
// in evening.hpp, which tests/evening.cpp tries with a simulated sound card.
#include <cstdio>
#include <format>

#include "evening.hpp"
#include "windows_card.hpp"

#include <conio.h>

namespace {
class console : public kit::person {
public:
  console() {
    typed_ = GetConsoleMode(in_, &mode_) != 0;
    // A click into the window would mark text, and the next key would then only end the marking,
    // not the sound. It is this window's own mode.
    if (typed_)
      SetConsoleMode(in_, (mode_ & ~DWORD(ENABLE_QUICK_EDIT_MODE)) | ENABLE_EXTENDED_FLAGS);
  }
  console(const console&) = delete;
  ~console() override {
    if (typed_)
      SetConsoleMode(in_, mode_ | ENABLE_EXTENDED_FLAGS);
  }
  [[nodiscard]] bool typed() const { return typed_; }

  void hear(const std::string& text) override {
    const auto out = kit::wide(text + "\n");
    DWORD done = 0;
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), out.c_str(), static_cast<DWORD>(out.size()),
                  &done, nullptr);
  }
  std::optional<std::string> answer() override {
    hear("");
    std::wstring line;
    wchar_t some[512];
    while (line.empty() || line.back() != L'\n') {
      DWORD got = 0;
      if (ReadConsoleW(in_, some, 512, &got, nullptr) == 0 || got == 0)
        return std::nullopt;
      line.append(some, got);
      if (line.front() == 26) // Ctrl+Z, a console's end of the input
        return std::nullopt;
    }
    return kit::utf8(line.c_str());
  }
  void forget(double seconds) override {
    FlushConsoleInputBuffer(in_);
    Sleep(static_cast<DWORD>(1000 * seconds));
    FlushConsoleInputBuffer(in_);
    while (_kbhit() != 0) // the second half of a key with two codes
      (void)_getwch();
  }
  bool pressed() override {
    bool any = false;
    for (; _kbhit() != 0; any = true)
      (void)_getwch();
    return any;
  }

private:
  HANDLE in_ = GetStdHandle(STD_INPUT_HANDLE);
  DWORD mode_ = 0;
  bool typed_ = false; // somebody sits at it
};
} // namespace

int main(int count, char**) {
  console window;
  if (count > 1 || !window.typed()) {
    std::printf("It takes no arguments and no input from a file: double-click it.\n");
    return 2;
  }
  wchar_t path[2048];
  const DWORD length = GetModuleFileNameW(nullptr, path, 2048);
  const auto here = std::filesystem::path(std::wstring(path, length)).parent_path();
  // The computer's own time, as the person sees it.
  SYSTEMTIME now;
  GetLocalTime(&now);
  const auto date = std::format("{:04}-{:02}-{:02} {:02}.{:02}", now.wYear, now.wMonth, now.wDay,
                                now.wHour, now.wMinute);
  int status = 1;
  try {
    kit::windows_card card;
    status = kit::evening(card, window, kit::song_from,
                          {.folder = here / ("evening " + date), .date = date})
                 .run();
  } catch (const std::exception& e) {
    window.hear(std::string("It cannot go on: ") + e.what());
  }
  window.hear("Press Enter to close this window.");
  window.forget(0.5);
  (void)window.answer();
  return status;
}
