// A sink whose UTC setter takes only the offset must not compile with host_events: it
// would be skipped and silently stop showing UTC. Case 0 compiles (a sink with the
// two-argument setters, one with none); each other case must fail with its static_assert's
// message (the CMake list in ../CMakeLists.txt).
#include <cstdint>
#include <vtr/log/record.hpp>
#include <vtr/log/sink.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/event_log.hpp>

namespace {

using namespace vtr;

// Shows UTC from the instant given.
struct two_argument_sink {
  void write(const log::record& /*r*/) noexcept {}
  void set_utc_offset(time::duration /*utc*/, time::instant /*since*/) noexcept {}
  void set_approximate_utc_offset(time::duration /*utc*/, time::instant /*since*/) noexcept {}
};
// Shows no UTC: host_events skips it.
struct plain_sink {
  void write(const log::record& /*r*/) noexcept {}
};
// The one-argument form of set_utc_offset alone.
struct one_argument_sink {
  void write(const log::record& /*r*/) noexcept {}
  void set_utc_offset(time::duration /*utc*/) noexcept {}
  void set_approximate_utc_offset(time::duration /*utc*/, time::instant /*since*/) noexcept {}
};
// The one-argument form of set_approximate_utc_offset alone.
struct one_argument_approximate_sink {
  void write(const log::record& /*r*/) noexcept {}
  void set_utc_offset(time::duration /*utc*/, time::instant /*since*/) noexcept {}
  void set_approximate_utc_offset(time::duration /*utc*/) noexcept {}
};

#if VTR_CASE == 0
using sinks_type = log::sinks<two_argument_sink, plain_sink>;
#elif VTR_CASE == 1
using sinks_type = log::sinks<one_argument_sink>;
#elif VTR_CASE == 2
using sinks_type = log::sinks<one_argument_approximate_sink>;
#endif

// Sets both offsets, which instantiates host_events' setters for each sink.
[[maybe_unused]] void set_both(web_host::host_events<web::event_log, sinks_type, true>& events) {
  events.ntp_rtc_time(std::int64_t{1});
  events.ntp_wall_time(std::int64_t{2});
}

} // namespace
