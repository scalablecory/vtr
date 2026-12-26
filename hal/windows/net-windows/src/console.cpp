// What a system_network has of the console: Ctrl-C, and lines for the person there. In a file of
// its own, so that a program that asks for neither has no handler and no printf.
#include <cstdio>
#include <mutex>
#include <string_view>
#include <vtr/io/error.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/net/system_network.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace vtr::net {

namespace {

class listener;
// Of the process: its console is. Windows calls the handler on a thread of its own.
std::mutex guard;          // of all that follows
listener* first = nullptr; // the calls of ctrl_c that wait

// One call that waits. Each sets the handler once more and takes it back once, without `guard`:
// Windows may hold a lock of its own around both this and the handler, which takes `guard`.
class listener {
public:
  // Throws: as iocp::doorbell::open.
  explicit listener(iocp::port& port) : bell(iocp::doorbell::open(port)) {
    {
      const std::scoped_lock lock(guard);
      next_ = first;
      first = this;
    }
    (void)::SetConsoleCtrlHandler(&pressed, TRUE);
  }
  ~listener() {
    (void)::SetConsoleCtrlHandler(&pressed, FALSE);
    const std::scoped_lock lock(guard);
    listener** at = &first;
    while (*at != this)
      at = &(*at)->next_;
    *at = next_;
  }
  listener(const listener&) = delete;
  listener& operator=(const listener&) = delete;

  iocp::doorbell bell;

private:
  // Whether somebody hears of it for the first time. If not, Windows ends the program.
  static BOOL WINAPI pressed(DWORD what) {
    if (what != CTRL_C_EVENT && what != CTRL_BREAK_EVENT)
      return FALSE;
    const std::scoped_lock lock(guard);
    BOOL news = FALSE;
    for (listener* each = first; each != nullptr; each = each->next_) {
      if (each->rung_)
        continue;
      each->rung_ = true;
      each->bell.ring();
      news = TRUE;
    }
    return news;
  }

  listener* next_ = nullptr;
  bool rung_ = false;
};

} // namespace

task<bool> system_network::ctrl_c(io::cancel_token stop) {
  listener self(port_);
  const bool heard = co_await self.bell.wait(stop);
  co_return heard;
}

void system_network::tell(std::string_view line) noexcept {
  std::printf("%.*s\n", static_cast<int>(line.size()), line.data());
  std::fflush(stdout);
}

} // namespace vtr::net
