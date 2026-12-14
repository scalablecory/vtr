// The Linux web host's main and its OS pieces (include/vtr/web/app.hpp): the options,
// the signals, getrandom(2), the realtime clock and /etc/resolv.conf. The signal handling is
// mirrored in examples/web-app/linux_common.hpp (watch_signals): change both.
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <string_view>
#include <sys/signalfd.h>
#include <unistd.h>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/web/app.hpp>

namespace vtr::web::linux_host {
namespace {

int signal_fd = -1;

::sigset_t stop_signals() {
  ::sigset_t s;
  ::sigemptyset(&s);
  ::sigaddset(&s, SIGINT);
  ::sigaddset(&s, SIGTERM);
  return s;
}

// The signalfd read's buffer: owned by the operation while it is in flight.
fixed_buffer_pool<sizeof(::signalfd_siginfo), 1> signal_pool;

// A port option's value: decimal digits alone, 1 to 65535; anything else exits.
std::uint16_t parse_port(std::string_view text) {
  unsigned value = 0;
  bool ok = !text.empty() && text.size() <= 5;
  for (char c : text) {
    ok = ok && c >= '0' && c <= '9';
    value = value * 10 + static_cast<unsigned>(c - '0');
  }
  if (!ok || value == 0 || value > 65535) {
    std::fprintf(stderr, "--port: not a port number (1 to 65535): %.*s\n",
                 static_cast<int>(text.size()), text.data());
    std::exit(2);
  }
  return static_cast<std::uint16_t>(value);
}

} // namespace

void install_signals() {
  const ::sigset_t s = stop_signals();
  if (::sigprocmask(SIG_BLOCK, &s, nullptr) != 0 ||
      (signal_fd = ::signalfd(-1, &s, SFD_CLOEXEC)) < 0) {
    std::perror("signalfd");
    std::exit(1);
  }
}

vtr::task<void> watch_signals(uring::ring& ring, io::cancel_source& stop) {
  auto c = co_await io::slot_awaiter<uring::read_ops>{ring, signal_pool.try_acquire(), signal_fd,
                                                      stop.token()};
  if (c.status) {
    stop.request_cancel();
  } else if (c.status.error() != io::error::canceled) {
    std::fprintf(stderr, "signalfd read failed; signals end the process\n");
    const ::sigset_t s = stop_signals();
    ::sigprocmask(SIG_UNBLOCK, &s, nullptr);
  }
}

random::key new_key() {
  random::getrandom_source source;
  random::generator g(random::key{0, 0});
  if (!random::seed_from(source, g)) {
    std::fprintf(stderr, "getrandom failed\n");
    std::exit(1);
  }
  return random::key{g.next(), g.next()};
}

std::int64_t realtime_clock::unix_time() const noexcept {
  ::timespec now{};
  ::clock_gettime(CLOCK_REALTIME, &now); // cannot fail for CLOCK_REALTIME and a valid pointer
  return now.tv_sec;
}

std::size_t system_name_servers(std::span<io::ipv4_address> out) noexcept {
  static char text[8192]; // resolv.conf(5) files are a few lines; the rest is not read
  const int fd = ::open("/etc/resolv.conf", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return 0;
  std::size_t size = 0;
  for (;;) {
    const ::ssize_t got = ::read(fd, text + size, sizeof text - size);
    if (got <= 0)
      break;
    size += static_cast<std::size_t>(got);
  }
  ::close(fd);
  return dns::parse_resolv_conf({text, size}, out);
}

} // namespace vtr::web::linux_host

// Usage: APP [--port N]
int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view option = argv[i];
    if (option == "--port" && i + 1 < argc) {
      vtr::web::linux_host::settings.port = vtr::web::linux_host::parse_port(argv[++i]);
    } else {
      std::fprintf(stderr, "usage: %s [--port N]\n", argv[0]);
      return 2;
    }
  }
  return vtr::platform::app_main();
}
