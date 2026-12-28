// The calls of calls.hpp that ask a person, over Windows' console. What is done with each key is in
// console_calls.hpp. In a file of its own, so that a program that asks nobody links nothing of it.
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vtr/secrets/bytes.hpp>
#include <vtr/secrets/console_calls.hpp>
#include <vtr/secrets/system.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace vtr::secrets {

namespace {

class windows_console {
public:
  windows_console() noexcept : keys_(::GetStdHandle(STD_INPUT_HANDLE)) {
    person_ = ::GetConsoleMode(keys_, &before_) != 0;
  }
  ~windows_console() { detail::erase(letter_); }
  windows_console(const windows_console&) = delete;
  windows_console& operator=(const windows_console&) = delete;

  [[nodiscard]] bool person() const noexcept { return person_; }

  bool hide() noexcept {
    // Ctrl-C as a key too: a program that it ends here would leave a console that shows nothing.
    const DWORD quiet = before_ & ~static_cast<DWORD>(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT |
                                                      ENABLE_PROCESSED_INPUT);
    if (::SetConsoleMode(keys_, quiet) == 0)
      return false;
    forget();
    return true;
  }
  void show() noexcept {
    forget();
    (void)::SetConsoleMode(keys_, before_);
  }

  typed read() noexcept {
    if (!person_)
      return next_byte();
    if (at_ == size_ && !next_letter())
      return {typed::what::failed};
    return {typed::what::byte, letter_[at_++]};
  }

  [[nodiscard]] bool waiting() const noexcept {
    constexpr DWORD step_ms = 5;
    for (int steps = 0; steps < 10; ++steps) {
      if (letter_waits())
        return true;
      ::Sleep(step_ms);
    }
    return letter_waits();
  }
  // Letting go of a key waits too, and the mouse: only a letter counts.
  [[nodiscard]] bool letter_waits() const noexcept {
    std::array<INPUT_RECORD, 128> events{};
    DWORD count = 0;
    if (::PeekConsoleInputW(keys_, events.data(), static_cast<DWORD>(events.size()), &count) == 0)
      return false;
    const bool any = std::ranges::any_of(std::span(events).first(count), [](const auto& one) {
      return one.EventType == KEY_EVENT && one.Event.KeyEvent.bKeyDown != 0 &&
             one.Event.KeyEvent.uChar.UnicodeChar != 0;
    });
    ::SecureZeroMemory(events.data(), sizeof events);
    return any;
  }
  void forget() const noexcept { (void)::FlushConsoleInputBuffer(keys_); }

  // The standard error, so that `program > file` still asks.
  static void say(std::string_view text) {
    const HANDLE screen = ::GetStdHandle(STD_ERROR_HANDLE);
    const auto size = static_cast<int>(std::min<std::size_t>(text.size(), 1u << 20));
    DWORD done = 0;
    if (DWORD mode = 0; ::GetConsoleMode(screen, &mode) == 0) {
      (void)::WriteFile(screen, text.data(), static_cast<DWORD>(size), &done, nullptr);
      return;
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0'); // never more than the bytes
    const int made = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), size, wide.data(), size);
    (void)::WriteConsoleW(screen, wide.data(), static_cast<DWORD>(made), &done, nullptr);
  }

  // Windows ends the program from a thread of its own, a moment later.
  static void interrupt() noexcept {
    if (::GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0) != 0)
      ::Sleep(1000);
  }

private:
  typed next_byte() const noexcept {
    std::byte one{};
    DWORD some = 0;
    if (::ReadFile(keys_, &one, 1, &some, nullptr) == 0)
      return {::GetLastError() == ERROR_BROKEN_PIPE ? typed::what::end : typed::what::failed};
    return some == 1 ? typed{typed::what::byte, one} : typed{typed::what::end};
  }

  // The next letter as UTF-8. Half of one that has two parts becomes a zero, which is no text.
  bool next_letter() noexcept {
    std::array<wchar_t, 2> parts{};
    int count = 0;
    do {
      DWORD some = 0;
      if (::ReadConsoleW(keys_, &parts[static_cast<std::size_t>(count)], 1, &some, nullptr) == 0 ||
          some != 1)
        return false;
      ++count;
    } while (count == 1 && parts[0] >= 0xd800 && parts[0] < 0xdc00);
    const int made = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, parts.data(), count,
                                           reinterpret_cast<char*>(letter_.data()),
                                           static_cast<int>(letter_.size()), nullptr, nullptr);
    ::SecureZeroMemory(parts.data(), sizeof parts);
    at_ = 0;
    size_ = static_cast<std::size_t>(made);
    if (made == 0) {
      letter_[0] = std::byte{};
      size_ = 1;
    }
    return true;
  }

  HANDLE keys_;
  DWORD before_ = 0; // the console's mode
  bool person_ = false;
  std::array<std::byte, 4> letter_{}; // the last one that was read
  std::size_t at_ = 0, size_ = 0;     // how much of it was given, and has
};
static_assert(console_calls<windows_console>);

// Held for a whole question. Of two at once the second would take the hidden console for the one to
// go back to, and the first would show it while the other is answered.
constinit SRWLOCK one_question = SRWLOCK_INIT;
struct alone {
  alone() noexcept { ::AcquireSRWLockExclusive(&one_question); }
  ~alone() { ::ReleaseSRWLockExclusive(&one_question); }
  alone(const alone&) = delete;
  alone& operator=(const alone&) = delete;
};

} // namespace

bytes ask_passphrase(std::string_view prompt) {
  const alone now;
  windows_console console;
  return console_steps::ask(console, prompt);
}
bytes ask_new_passphrase(std::string_view prompt) {
  const alone now;
  windows_console console;
  return console_steps::ask_new(console, prompt);
}

} // namespace vtr::secrets
