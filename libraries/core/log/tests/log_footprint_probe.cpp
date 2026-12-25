// log_call_site_footprint's object: call sites the configuration compiles out, beside an
// empty function with the same parameters, compiled with the preset's flags. The gate
// holds each to the empty one's size (decision 0108 item 22: a disabled level or
// category, or no sink, costs no code at the call site). probe_enabled is the same call
// with the level kept, so a mutation that turns filtering off grows the others to it.
#include <cstdint>
#include <vtr/io/address.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>

// A named namespace, so the probes below that take these types have external linkage.
namespace log_probe {

struct quiet : vtr::log::config {
  static constexpr vtr::log::level min_level = vtr::log::level::warning;
  template <vtr::log::category C>
  static constexpr bool enabled = C.id != vtr::log::cat::dns.id;
};

using rec = vtr::log::recording_sink<1>;
using some_sink = vtr::log::logger<quiet, vtr::log::sinks<rec>>;
using no_sink = vtr::log::logger<vtr::log::config, vtr::log::sinks<>>;
// A logger with a run-time level per category up to dhcp's.
struct levelled : vtr::log::config {
  static constexpr std::size_t level_slots = vtr::log::cat::dhcp.id + 1;
};
using levelled_sink = vtr::log::logger<levelled, vtr::log::sinks<rec>>;

} // namespace log_probe
using log_probe::levelled_sink;
using log_probe::no_sink;
using log_probe::some_sink;

void probe_empty(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s);
void probe_level_compiled_out(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s);
void probe_category_compiled_out(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s);
void probe_no_sink(no_sink& lg, vtr::io::ipv4_address a, std::uint32_t s);
void probe_enabled(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s);
void probe_operation_compiled_out(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s);
void probe_operation_enabled(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s);
void probe_levelled(levelled_sink& lg, vtr::io::ipv4_address a);

// External and not inlined, so each is its own symbol in the object.
[[gnu::noinline]] void probe_empty(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s) {
  (void)lg;
  (void)a;
  (void)s;
}
[[gnu::noinline]] void probe_level_compiled_out(some_sink& lg, vtr::io::ipv4_address a,
                                                std::uint32_t s) {
  lg.info<vtr::log::cat::dhcp, "lease {addr} for {lease_s}s">(a, s);
}
[[gnu::noinline]] void probe_category_compiled_out(some_sink& lg, vtr::io::ipv4_address a,
                                                   std::uint32_t s) {
  lg.error<vtr::log::cat::dns, "answer {addr} ttl {ttl_s}">(a, s);
}
[[gnu::noinline]] void probe_no_sink(no_sink& lg, vtr::io::ipv4_address a, std::uint32_t s) {
  lg.error<vtr::log::cat::dhcp, "lease {addr} for {lease_s}s">(a, s);
}
[[gnu::noinline]] void probe_enabled(some_sink& lg, vtr::io::ipv4_address a, std::uint32_t s) {
  lg.error<vtr::log::cat::dhcp, "lease {addr} for {lease_s}s">(a, s);
}
// An operation whose start's level is compiled out (decision 0244 item 7): its token is
// empty, so the start, a progress and both ends are no code at all.
[[gnu::noinline]] void probe_operation_compiled_out(some_sink& lg, vtr::io::ipv4_address a,
                                                    std::uint32_t s) {
  auto op = lg.start<vtr::log::cat::dhcp, "renew {addr}">(a);
  op.progress<"sent {n}">(s);
  op.done<"lease {lease_s}s">(s);
  op.failed<"no answer">();
}
// The same with the level kept: a mutation that turns the filter off grows the one above
// to this.
[[gnu::noinline]] void probe_operation_enabled(some_sink& lg, vtr::io::ipv4_address a,
                                               std::uint32_t s) {
  auto op = lg.start<vtr::log::level::error, vtr::log::cat::dhcp, "renew {addr}">(a);
  op.progress<"sent {n}">(s);
  op.done<"lease {lease_s}s">(s);
}

// Run-time levels and an open token, built with each preset's pointer width (the 32-bit
// ones included): the token holds its logger's pointer, its id and parent and its start.
static_assert(
    sizeof(vtr::log::operation<levelled_sink, vtr::log::level::info, vtr::log::cat::dhcp>) <= 24);
[[gnu::noinline]] void probe_levelled(levelled_sink& lg, vtr::io::ipv4_address a) {
  (void)lg.set_level(vtr::log::cat::dhcp, vtr::log::level::debug);
  auto op = lg.start<vtr::log::cat::dhcp, "renew {addr}">(a);
  op.done<"bound">();
}
