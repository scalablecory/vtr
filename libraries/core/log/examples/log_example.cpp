// A logger with two sinks, the console (stdout here, through a small output type) and a
// recording, filled by a burst larger than its ring: the drops are reported in the log.
// Runs as log_example_runs; prints the lines it logged.
#include <cstdio>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>

namespace {

struct stdout_out {
  void write(std::string_view s) noexcept { std::fwrite(s.data(), 1, s.size(), stdout); }
};

// A clock that moves 1.5 ms per read.
struct demo_clock {
  vtr::time::instant at{};
  vtr::time::instant now() noexcept {
    at += vtr::time::microseconds(1500);
    return at;
  }
};

struct small : vtr::log::config {
  static constexpr std::size_t ring_records = 8;
  static constexpr vtr::log::level min_level = vtr::log::level::debug;
};

} // namespace

int main() {
  using namespace vtr;
  using console = log::console_sink<stdout_out>;
  using recording = log::recording_sink<32>;
  using both = log::sinks<console, recording>;
  demo_clock clock;
  log::logger<small, both> lg(
      time::clock_ref(clock),
      both(console(stdout_out{}, {.colors = false, .uptime_origin = {}}), recording{}));

  lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(
      io::ipv4_address::from_octets(10, 0, 2, 15), 86400u);
  lg.debug<log::cat::dns, "query {name} answered in {took}">("example.org",
                                                             time::microseconds(1234));
  lg.warning<log::cat::tls, "handshake failed: alert {alert} from {peer}">(
      40u, io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1));
  lg.drain_some(8);
  for (int i = 0; i < 12; ++i) // 8 fit; 4 are dropped and reported before the next
    lg.info<log::cat::http, "GET /items/{id} {status}">(i, 200u);
  lg.drain_some(8);
  lg.notice<log::cat::app, "done">();
  lg.drain_some(8);

  const log::logger_stats st = lg.stats();
  const auto& rec = lg.sinks().get<1>();
  std::printf("written %llu, dropped %llu, recorded %zu\n",
              static_cast<unsigned long long>(st.written),
              static_cast<unsigned long long>(st.dropped), rec.size());
  return st.dropped == 4 && st.drop_reports == 1 && rec.size() == 13 ? 0 : 1;
}
