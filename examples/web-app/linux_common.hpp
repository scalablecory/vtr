// Pieces shared by the two Linux composition roots: argument parsing, signal-driven stop,
// and stderr telemetry.
#pragma once

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string_view>
#include <sys/signalfd.h>
#include <vtr/charconv/integer.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/uring/ring.hpp>

namespace web_app::linux_host {

struct options {
  const char* interface = "tap0";
  const char* hostname = "vtr";
  std::uint16_t port = 80;
  std::uint16_t discard_port = 9, chargen_port = 19; // TCP discard and chargen (bulk.hpp)
  const char* lease_file = nullptr;                  // TAP build: DHCP lease kept across restarts
};

// A port option's value: decimal digits alone, 1 to 65535. Anything else exits with a
// message (review M4RR-5: atoi took "abc" for 0, an ephemeral port then advertised over
// DNS-SD, and 70000 for 4464). Mirrored in
// platforms/web-host/linux/include/vtr/web_host/linux_options.hpp: change both.
inline std::uint16_t parse_port(std::string_view option, std::string_view text) {
  const auto value = vtr::charconv::to_integer<std::uint16_t>(text);
  if (text.size() > 5 || !value.has_value() || *value == 0) {
    std::fprintf(stderr, "%.*s: not a port number (1 to 65535): %.*s\n",
                 static_cast<int>(option.size()), option.data(), static_cast<int>(text.size()),
                 text.data());
    std::exit(2);
  }
  return *value;
}

inline options parse(int argc, char** argv) {
  options o;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string_view k = argv[i];
    if (k == "--interface")
      o.interface = argv[i + 1];
    else if (k == "--hostname") {
      o.hostname = argv[i + 1];
      if (!vtr::mdns::valid_hostname(o.hostname)) { // the responder would not start
        std::fprintf(stderr, "--hostname: 1 to %zu bytes: %s\n", vtr::mdns::max_hostname,
                     o.hostname);
        std::exit(2);
      }
    } else if (k == "--lease-file")
      o.lease_file = argv[i + 1];
    else if (k == "--port")
      o.port = parse_port(k, argv[i + 1]);
    else if (k == "--discard-port")
      o.discard_port = parse_port(k, argv[i + 1]);
    else if (k == "--chargen-port")
      o.chargen_port = parse_port(k, argv[i + 1]);
  }
  return o;
}

// The host's wall clock: Linux compositions send a Date field (RFC 9110 6.6.1).
inline std::int64_t unix_time() noexcept {
  timespec ts{};
  clock_gettime(CLOCK_REALTIME, &ts);
  return ts.tv_sec;
}

// SIGINT and SIGTERM are blocked and read from a signalfd on the ring, so waiting for them
// takes no wakeups (they were a flag checked every 100 ms).
inline int signal_fd = -1;
inline ::sigset_t stop_signals() {
  ::sigset_t s;
  ::sigemptyset(&s);
  ::sigaddset(&s, SIGINT);
  ::sigaddset(&s, SIGTERM);
  return s;
}
inline void install_signals() {
  // A reader of stdout or stderr that goes makes a write fail with EPIPE instead of
  // ending the server.
  std::signal(SIGPIPE, SIG_IGN);
  const ::sigset_t s = stop_signals();
  if (::sigprocmask(SIG_BLOCK, &s, nullptr) != 0 ||
      (signal_fd = ::signalfd(-1, &s, SFD_CLOEXEC)) < 0) {
    std::perror("signalfd");
    std::exit(1);
  }
}
// The read's buffer: owned by the operation while it is in flight, so not in the frame;
// from the system pages on the first read (decision 0113 item 7).
inline vtr::paged_buffer_pool<> signal_pool{sizeof(::signalfd_siginfo)};
// Cancels `stop` when SIGINT or SIGTERM arrives. If the read fails, the signals are
// unblocked again, so they end the process the default way rather than being lost.
inline vtr::task<void> watch_signals(vtr::uring::ring& r, vtr::io::cancel_source& stop) {
  auto c = co_await vtr::io::slot_awaiter<vtr::uring::read_ops>{r, signal_pool.try_acquire(),
                                                                signal_fd, stop.token()};
  if (c.status) {
    stop.request_cancel();
  } else if (c.status.error() != vtr::io::error::canceled) {
    std::fprintf(stderr, "signalfd read failed; signals end the process\n");
    const ::sigset_t s = stop_signals();
    ::sigprocmask(SIG_UNBLOCK, &s, nullptr);
  }
}

// How long the process waits at its end for clients that don't take their answers
// (http::server_config::cut).
inline constexpr vtr::time::duration last_answers = vtr::time::seconds(5);

// The process's root generator, keyed from getrandom(2); every secret and seed in the
// composition (stack key, DHCP and mDNS generators) is drawn from it. Exits on failure.
inline vtr::random::generator& root_rng() {
  static vtr::random::generator g = [] {
    try {
      return vtr::random::generator::from(vtr::random::getrandom_source{});
    } catch (const vtr::io_failure&) {
      std::fprintf(stderr, "getrandom failed\n");
      std::exit(1);
    }
  }();
  return g;
}
inline vtr::random::key new_key() {
  auto& g = root_rng();
  return vtr::random::key{g.next(), g.next()};
}

inline void to_stderr(void*, std::string_view s) noexcept {
  std::fwrite(s.data(), 1, s.size(), stderr);
}

// The io_uring ring's counters (report.hpp reporter).
template <class Emit>
void report_ring(Emit&& emit, const vtr::uring::ring& r) {
  const auto& s = r.stats();
  const vtr::telemetry::counter c[] = {
      {"enters", s.enters}, {"sqes", s.sqes}, {"cqes", s.cqes}, {"cancels", s.cancels}};
  emit("uring", std::span<const vtr::telemetry::counter>(c));
}

inline void say(const char* fmt, auto... args) {
  std::fprintf(stdout, fmt, args...);
  std::fflush(stdout);
}

} // namespace web_app::linux_host
