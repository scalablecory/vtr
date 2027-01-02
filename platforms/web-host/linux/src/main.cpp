// The Linux web host's main and its OS pieces (include/vtr/web/app.hpp): the options, the
// descriptor limit, the signals, getrandom(2), the realtime clock and /etc/resolv.conf. The signal
// handling is mirrored in examples/web-app/linux_common.hpp (watch_signals): change both.
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <limits>
#include <net/if.h>
#include <string_view>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <unistd.h>
#include <vtr/allocators/new_or_crash.hpp>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/linux_options.hpp>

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

// The signalfd read's buffer: owned by the operation while it is in flight; from the system
// pages on the first read (decision 0113 item 7).
paged_buffer_pool<> signal_pool{sizeof(::signalfd_siginfo)};

} // namespace

namespace {
// RLIMIT_NOFILE, its soft limit raised to its hard one. Exits when it cannot be read.
::rlim_t raised_descriptors() noexcept {
  ::rlimit limit{};
  if (::getrlimit(RLIMIT_NOFILE, &limit) != 0) {
    std::perror("getrlimit(RLIMIT_NOFILE)");
    std::exit(2);
  }
  if (limit.rlim_cur != limit.rlim_max) {
    ::rlimit raised = limit;
    raised.rlim_cur = limit.rlim_max;
    if (::setrlimit(RLIMIT_NOFILE, &raised) == 0) // the hard limit may be over nr_open
      limit = raised;
  }
  return limit.rlim_cur;
}
} // namespace

unsigned connections_by_descriptors() noexcept {
  constexpr unsigned kept = 2 + descriptor_reserve + refusal_descriptors; // 2: the listeners
  const ::rlim_t allowed = raised_descriptors();
  if (allowed <= kept) {
    std::fprintf(stderr,
                 "RLIMIT_NOFILE allows %llu descriptors, and the host needs %u for itself "
                 "and one for each connection\n",
                 static_cast<unsigned long long>(allowed), kept);
    std::exit(2);
  }
  return static_cast<unsigned>(
      std::min<::rlim_t>(allowed - kept, std::numeric_limits<unsigned>::max()));
}

void reserve_descriptors(unsigned connections) noexcept {
  const ::rlim_t allowed = raised_descriptors();
  const unsigned long long needed = descriptors_needed(connections);
  if (allowed != RLIM_INFINITY && allowed < needed) {
    std::fprintf(stderr,
                 "web::connection_limit: %u connections need %llu descriptors (two listeners, "
                 "their accept queues and %u more), and RLIMIT_NOFILE allows %llu\n",
                 connections, needed, descriptor_reserve, static_cast<unsigned long long>(allowed));
    std::exit(2);
  }
}

void install_signals() {
  // A reader of stdout or stderr that goes (`hello_web 2>&1 | head`) makes a write fail
  // with EPIPE, counted by the log's output, instead of ending the server.
  std::signal(SIGPIPE, SIG_IGN);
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

namespace {
// /etc/resolv.conf's text (empty when it cannot be read), in a buffer of its own that the
// next call overwrites.
std::string_view resolv_conf_text() noexcept {
  static char text[8192]; // resolv.conf(5) files are a few lines; the rest is not read
  const int fd = ::open("/etc/resolv.conf", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return {};
  std::size_t size = 0;
  for (;;) {
    const ::ssize_t got = ::read(fd, text + size, sizeof text - size);
    if (got <= 0)
      break;
    size += static_cast<std::size_t>(got);
  }
  ::close(fd);
  return {text, size};
}
} // namespace

std::size_t system_name_servers(std::span<io::ipv4_address> out) noexcept {
  return dns::parse_resolv_conf(resolv_conf_text(), out);
}

std::size_t system_name_servers(std::span<io::ipv6_address> out) noexcept {
  return dns::parse_resolv_conf(resolv_conf_text(), out);
}

} // namespace vtr::web::linux_host

// Usage: APP [--port N] [--https-port N] [--interface IF] [--arena-page BYTES]
// [--dns-timeout-ms MS] [--h3-connections N] (the second for an application that asks for
// HTTPS, the third for one that asks for mDNS; the fourth the request arenas' page size,
// web_host::default_arena_page_bytes by default; the fifth the first round's wait of the
// resolvers, web::ntp's and the fetcher's, dns::config's by default; the last the QUIC
// connections HTTP/3 serves at once, for one that asks for web::h3, its option's by default)
int main(int argc, char** argv) {
  namespace host = vtr::web::linux_host;
  for (int i = 1; i < argc; ++i) {
    const std::string_view option = argv[i];
    if (option == "--port" && i + 1 < argc) {
      host::settings.port = host::parse_port(option, argv[++i]);
    } else if (option == "--https-port" && i + 1 < argc) {
      host::settings.https_port = host::parse_port(option, argv[++i]);
    } else if (option == "--interface" && i + 1 < argc && std::strlen(argv[i + 1]) > 0 &&
               std::strlen(argv[i + 1]) < IF_NAMESIZE) {
      host::settings.interface = argv[++i];
    } else if (option == "--arena-page" && i + 1 < argc) {
      host::settings.arena_page_bytes = host::parse_page_bytes(option, argv[++i]);
    } else if (option == "--dns-timeout-ms" && i + 1 < argc) {
      host::settings.dns_timeout_ms = host::parse_timeout_ms(option, argv[++i]);
    } else if (option == "--h3-connections" && i + 1 < argc) {
      host::settings.h3_connections = host::parse_connections(option, argv[++i]);
    } else {
      std::fprintf(stderr,
                   "usage: %s [--port N] [--https-port N] [--interface IF] [--arena-page BYTES] "
                   "[--dns-timeout-ms MS] [--h3-connections N]\n",
                   argv[0]);
      return 2;
    }
  }
  return vtr::platform::app_main();
}
