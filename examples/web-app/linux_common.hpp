// Pieces shared by the two Linux composition roots: argument parsing, signal-driven stop,
// and stderr telemetry.
#pragma once

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string_view>
#include <vtr/exec/executor.hpp>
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

inline options parse(int argc, char** argv) {
  options o;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string_view k = argv[i];
    if (k == "--interface")
      o.interface = argv[i + 1];
    else if (k == "--hostname")
      o.hostname = argv[i + 1];
    else if (k == "--lease-file")
      o.lease_file = argv[i + 1];
    else if (k == "--port")
      o.port = static_cast<std::uint16_t>(std::atoi(argv[i + 1]));
    else if (k == "--discard-port")
      o.discard_port = static_cast<std::uint16_t>(std::atoi(argv[i + 1]));
    else if (k == "--chargen-port")
      o.chargen_port = static_cast<std::uint16_t>(std::atoi(argv[i + 1]));
  }
  return o;
}

// The host's wall clock: Linux compositions send a Date field (RFC 9110 6.6.1).
inline std::int64_t unix_time() noexcept {
  timespec ts{};
  clock_gettime(CLOCK_REALTIME, &ts);
  return ts.tv_sec;
}

inline volatile std::sig_atomic_t stop_requested = 0;
inline void on_signal(int) { stop_requested = 1; }
inline void install_signals() {
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
}
// Cancels `stop` once a signal arrived (checked every 100 ms).
inline vtr::task<void> watch_signals(vtr::exec::executor& ex, vtr::io::cancel_source& stop) {
  while (!stop_requested && !stop.requested())
    co_await ex.sleep_for(vtr::time::milliseconds(100));
  stop.request_cancel();
}

// The process's root generator, keyed from getrandom(2); every secret and seed in the
// composition (stack key, DHCP and mDNS generators) is drawn from it. Exits on failure.
inline vtr::random::generator& root_rng() {
  static vtr::random::generator g = [] {
    vtr::random::getrandom_source src;
    vtr::random::generator r(vtr::random::key{0, 0});
    if (!vtr::random::seed_from(src, r)) {
      std::fprintf(stderr, "getrandom failed\n");
      std::exit(1);
    }
    return r;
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
