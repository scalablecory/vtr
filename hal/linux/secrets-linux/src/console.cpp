// The calls of calls.hpp that ask a person, over Linux's terminal. What is done with each key is in
// console_calls.hpp. In a file of its own, so that a program that asks nobody links nothing of it.
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <mutex>
#include <poll.h>
#include <string_view>
#include <termios.h>
#include <unistd.h>
#include <vtr/secrets/console_calls.hpp>
#include <vtr/secrets/system.hpp>

namespace vtr::secrets {

namespace {

class linux_console {
public:
  static bool person() noexcept { return ::isatty(STDIN_FILENO) == 1; }

  bool hide() noexcept {
    if (::tcgetattr(STDIN_FILENO, &before_) != 0)
      return false;
    ::termios quiet = before_;
    // ISIG too: a program that Ctrl-C ends here would leave a terminal that shows nothing.
    quiet.c_lflag &= ~static_cast<::tcflag_t>(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    quiet.c_cc[VMIN] = 1;
    quiet.c_cc[VTIME] = 0;
    // tcsetattr succeeds when it could do any of it, so it is asked what it did.
    ::termios now{};
    if (set(quiet) && ::tcgetattr(STDIN_FILENO, &now) == 0 && now.c_lflag == quiet.c_lflag)
      return true;
    show();
    return false;
  }
  void show() noexcept { (void)set(before_); }

  static typed read() noexcept {
    for (;;) {
      std::byte one{};
      const ::ssize_t some = ::read(STDIN_FILENO, &one, 1);
      if (some == 1)
        return {typed::what::byte, one};
      if (some == 0)
        return {typed::what::end};
      if (errno != EINTR)
        return {typed::what::failed};
    }
  }
  static bool waiting() noexcept {
    constexpr int ms = 50;
    ::pollfd input{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
    int ready = 0;
    do
      ready = ::poll(&input, 1, ms);
    while (ready < 0 && errno == EINTR);
    // A terminal that is gone is ready too, with nothing to read.
    return ready > 0 && (input.revents & POLLIN) != 0;
  }
  static void forget() noexcept { (void)::tcflush(STDIN_FILENO, TCIFLUSH); }
  // The standard error, so that `program > file` still asks.
  static void say(std::string_view text) noexcept {
    while (!text.empty()) {
      const ::ssize_t some = ::write(STDERR_FILENO, text.data(), text.size());
      if (some < 0 && errno == EINTR)
        continue;
      if (some <= 0)
        return;
      text.remove_prefix(static_cast<std::size_t>(some));
    }
  }
  static void interrupt() noexcept { (void)std::raise(SIGINT); }

private:
  static bool set(const ::termios& to) noexcept {
    while (::tcsetattr(STDIN_FILENO, TCSAFLUSH, &to) != 0)
      if (errno != EINTR)
        return false;
    return true;
  }
  ::termios before_{};
};
static_assert(console_calls<linux_console>);

// Held for a whole question. Of two at once the second would take the hidden terminal for the one
// to go back to, and the first would show it while the other is answered.
constinit std::mutex one_question;

} // namespace

bytes ask_passphrase(std::string_view prompt) {
  const std::scoped_lock alone(one_question);
  linux_console console;
  return console_steps::ask(console, prompt);
}
bytes ask_new_passphrase(std::string_view prompt) {
  const std::scoped_lock alone(one_question);
  linux_console console;
  return console_steps::ask_new(console, prompt);
}

} // namespace vtr::secrets
