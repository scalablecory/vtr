// What a call site pays: a record with two fields put in the ring (level enabled), the
// same call compiled out; and what the drain pays per record to write the console's line.
#include <cstdint>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/io/address.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>

namespace {

struct bench_clock {
  std::int64_t ns = 0;
  vtr::time::instant now() noexcept { return vtr::time::instant{++ns}; }
};

// Takes the record and discards it.
struct null_sink {
  void write(const vtr::log::record& r) noexcept { vtr::bench::do_not_optimize(r.at); }
};

// Counts the console's bytes.
struct null_out {
  std::size_t bytes = 0;
  void write(std::string_view s) noexcept {
    bytes += s.size();
    vtr::bench::do_not_optimize(s.data());
  }
};

struct quiet : vtr::log::config {
  static constexpr vtr::log::level min_level = vtr::log::level::warning;
};

using kept = vtr::log::logger<vtr::log::config, vtr::log::sinks<null_sink>>;
using compiled_out = vtr::log::logger<quiet, vtr::log::sinks<null_sink>>;
using console = vtr::log::console_sink<null_out>;
using console_logger = vtr::log::logger<vtr::log::config, vtr::log::sinks<console>>;
using shared_console = vtr::log::console_sink<vtr::log::text_target>;
using shared_logger = vtr::log::logger<vtr::log::config, vtr::log::sinks<shared_console>>;

constexpr vtr::io::ipv4_address addr = vtr::io::ipv4_address::from_octets(10, 0, 2, 15);

} // namespace

// The drain runs every 32 calls (a ring never fills), its cost included.
BENCHMARK("log: an enabled call (clock, two fields into the ring), drained to a null sink", n) {
  static bench_clock clock;
  static kept lg(vtr::time::clock_ref(clock), vtr::log::sinks<null_sink>(null_sink{}));
  for (std::uint64_t i = 0; i < n; ++i) {
    lg.info<vtr::log::cat::dhcp, "lease {addr} for {lease_s}s">(addr,
                                                                static_cast<std::uint32_t>(i));
    if ((i & 31) == 31)
      lg.drain_some(32);
  }
  lg.drain_some(64);
}

BENCHMARK("log: the same call with its level compiled out", n) {
  static bench_clock clock;
  static compiled_out lg(vtr::time::clock_ref(clock), vtr::log::sinks<null_sink>(null_sink{}));
  for (std::uint64_t i = 0; i < n; ++i) {
    auto s = static_cast<std::uint32_t>(i);
    vtr::bench::do_not_optimize(s);
    lg.info<vtr::log::cat::dhcp, "lease {addr} for {lease_s}s">(addr, s);
  }
}

BENCHMARK("log: a call and its console line (fields formatted, a request path escaped)", n) {
  static bench_clock clock;
  static console_logger lg(
      vtr::time::clock_ref(clock),
      vtr::log::sinks<console>(console(null_out{}, {.colors = true, .uptime_origin = {}})));
  for (std::uint64_t i = 0; i < n; ++i) {
    lg.info<vtr::log::cat::http, "{method} {path} {status} {took}">(
        "GET", "/items/42?q=caf\xc3\xa9", 200u,
        vtr::time::microseconds(static_cast<std::int64_t>(i)));
    lg.drain_some(1);
  }
}

// Counts the console's bytes, called out of line as the paced console's window is.
struct outlined_out {
  std::size_t bytes = 0;
  [[gnu::noinline]] void write(std::string_view s) noexcept {
    bytes += s.size();
    vtr::bench::do_not_optimize(s.data());
  }
};
using outlined_console = vtr::log::console_sink<outlined_out>;
using outlined_logger = vtr::log::logger<vtr::log::config, vtr::log::sinks<outlined_console>>;

// The line into an output called out of line (the paced console's window): the direct call
// the next case replaces with an indirect one.
BENCHMARK("log: the same console line into an out-of-line output", n) {
  static bench_clock clock;
  static outlined_logger lg(vtr::time::clock_ref(clock),
                            vtr::log::sinks<outlined_console>(outlined_console(
                                outlined_out{}, {.colors = true, .uptime_origin = {}})));
  for (std::uint64_t i = 0; i < n; ++i) {
    lg.info<vtr::log::cat::http, "{method} {path} {status} {took}">(
        "GET", "/items/42?q=caf\xc3\xa9", 200u,
        vtr::time::microseconds(static_cast<std::int64_t>(i)));
    lg.drain_some(1);
  }
}

// The same line through a text_target (an output chosen at run time) over an out-of-line
// output: the indirect call per console_chunk bytes that sharing one formatter costs.
BENCHMARK("log: the same console line through a text_target", n) {
  static bench_clock clock;
  static outlined_out out;
  static shared_logger lg(vtr::time::clock_ref(clock),
                          vtr::log::sinks<shared_console>(shared_console(
                              vtr::log::text_target(out), {.colors = true, .uptime_origin = {}})));
  for (std::uint64_t i = 0; i < n; ++i) {
    lg.info<vtr::log::cat::http, "{method} {path} {status} {took}">(
        "GET", "/items/42?q=caf\xc3\xa9", 200u,
        vtr::time::microseconds(static_cast<std::int64_t>(i)));
    lg.drain_some(1);
  }
}

VTR_BENCH_MAIN
