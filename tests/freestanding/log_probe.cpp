// Compiled only in the freestanding profiles, beside probe.cpp: instantiates log's
// operations and run-time levels (header templates no library source builds) on a logger
// with level slots, so their code is compiled for every freestanding target, the 32-bit
// ones (qemu-cortex-m, qemu-riscv32) included, and the token's size is checked at each
// pointer width (decision 0238). Built, never run.
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/io/address.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/operation.hpp>
#include <vtr/log/recording.hpp>

#if __STDC_HOSTED__
#error "log_probe must be compiled freestanding"
#endif

namespace log_freestanding {

// A run-time level per category up to dhcp's, debug kept in the program.
struct levelled : vtr::log::config {
  static constexpr vtr::log::level min_level = vtr::log::level::debug;
  static constexpr std::size_t level_slots = vtr::log::cat::dhcp.id + 1;
};
using logger_type = vtr::log::logger<levelled, vtr::log::sinks<vtr::log::recording_sink<4>>>;
using lease_op = vtr::log::operation<logger_type, vtr::log::level::info, vtr::log::cat::dhcp>;

// The logger's pointer, the id and parent, and the start's instant.
static_assert(sizeof(lease_op) <= 24);

// A console line's output that keeps nothing.
struct nowhere {
  void write(std::string_view) noexcept {}
};

} // namespace log_freestanding

// An exchange with a step, a child that fails, a level changed, a token released and
// resumed, and the console's operation line.
extern "C" std::uint32_t vtr_freestanding_log_probe(log_freestanding::logger_type& lg,
                                                    vtr::io::ipv4_address offered) {
  (void)lg.set_level(vtr::log::cat::dhcp, vtr::log::level::debug);
  auto exchange = lg.start<vtr::log::cat::dhcp, "discover">();
  exchange.progress<"offered {addr}">(offered);
  auto probe = lg.start<vtr::log::cat::dhcp, "probe {addr}">(exchange.id(), offered);
  probe.failed<"in use">();
  vtr::log::op_parts parts = exchange.release();
  log_freestanding::lease_op resumed = lg.resume<vtr::log::level::info, vtr::log::cat::dhcp>(parts);
  resumed.done<"bound {addr}">(offered);
  log_freestanding::nowhere out;
  vtr::log::write_elapsed(out, vtr::time::milliseconds(3));
  const std::size_t written = lg.drain_some(8);
  return static_cast<std::uint32_t>(written) +
         (lg.level_of(vtr::log::cat::dhcp).has_value() ? 1u : 0u);
}
