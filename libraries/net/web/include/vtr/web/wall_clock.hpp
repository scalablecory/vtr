// The time of day a handler reads (decision 0108 items 10 and 11, amendments A2 and A4):
// `web::wall_clock`, a clock disciplined by the host's NTP service (`web::ntp`,
// platforms/web-host), which a handler takes by reference as state. It is one type on
// every host: it reads the host's raw monotonic clock through one function pointer the
// host sets, maps it through an `ntp::steered_clock` the service adjusts, and converts the
// result (TAI) to Unix time through the leap table. It never sets a system clock.
//
// Each reading carries its quality (`time_quality`, a value a handler branches on): the
// host's real-time clock's time from its seed (`seed`) until the service's first
// adjustment (`rtc`: nothing synchronized it); NTP's from that adjustment until `holdover`
// passes with none (`synchronized`); and after that the same clock running free on the
// frequency the discipline last set (`past_holdover`), until the next adjustment makes it
// `synchronized` again. With neither a seed nor an adjustment there is no time (`now()` is
// empty): a handler then answers `web::unavailable`. The router's Date (this is a
// date_source, `unix_time`) is the time only when NTP set it (amendment A4): an RTC's time
// is not "a reasonable approximation of the current instant in UTC" (RFC 9110 5.6.7) that
// anything checked, so before the first adjustment no Date is sent (6.6.1).
//
// The raw clock starts at the leap table's last change (its newest UTC midnight, as TAI),
// or where the RTC says (`seed`), so the first step brings it to the servers' time (the
// discipline's initial steps have no panic bound) and the clock always has UTC: NTP's era
// is resolved about it.
//
// `status()` is the service's state as values (amendment A2): ntp's system and per-source
// snapshots, the pool's replacements and counters; no formatting here. One core: the
// clock is read and adjusted on the core that runs the service (item 12).
//
// The ntp library is named in full (`vtr::ntp::`): in namespace vtr::web, `ntp` is the
// host option web::ntp once its header is seen.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vtr/io/address.hpp>
#include <vtr/ntp/discipline.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/pool.hpp>
#include <vtr/ntp/snapshot.hpp>
#include <vtr/timebase/timescale.hpp>

namespace vtr::web {

struct clock_stability; // <vtr/web/stability.hpp> (platforms/web-host), with web::stability

// Where a reading's time comes from (the header comment).
enum class time_quality : std::uint8_t {
  rtc,           // the RTC's, from the seed: not synchronized, so no offset, stratum or age
  synchronized,  // NTP's, within the holdover of the last adjustment
  past_holdover, // NTP's, running free past the holdover with no adjustment
};

// A reading of the disciplined clock. `offset`, `since_sync`, `stratum` and `leap` are the
// last adjustment's (synchronized, past_holdover); an `rtc` reading has none to claim and
// leaves them at their defaults (stratum 16 and leap 3: unsynchronized, RFC 5905 7.3).
struct wall_time {
  std::int64_t unix_ns = 0; // UTC as POSIX counts it (86,400 s a day), in nanoseconds
  // The clock's offset from NTP's time as of the last adjustment (s): a slew's combined
  // offset, or what a step left (about zero), never the step itself, which is not an error
  // of the clock it set (decision 0108 amendment A5).
  double offset = 0.0;
  double since_sync = 0.0;             // since that adjustment (s)
  std::uint8_t stratum = 16, leap = 3; // the service's (RFC 5905 11.2), at that adjustment
  time_quality quality = time_quality::rtc;
};

// The most sources and remembered replacements a status reports.
inline constexpr std::size_t max_time_sources = 8;
inline constexpr std::size_t max_replaced_sources = 8;

// One source of the service: its server (an IPv4 one as a mapped address), ntp's view of
// it, and how long ago the pool added it.
struct time_source {
  io::ipv6_endpoint server{};
  vtr::ntp::source_snapshot state{};
  double since_added = 0.0; // s
};

// A source the pool replaced: its server, how long ago and why.
struct replaced_time_source {
  io::ipv6_endpoint server{};
  double ago = 0.0; // s
  vtr::ntp::replace_reason why = vtr::ntp::replace_reason::unreachable;
};

// The service's state at one moment (amendment A2), as values.
struct time_status {
  const char* name = nullptr; // the pool's name; nullptr: no service
  std::size_t wanted = 0;     // web::ntp's .servers
  vtr::ntp::system_snapshot system{};
  std::array<time_source, max_time_sources> sources{};
  std::size_t source_count = 0; // sources[0, source_count) are in use
  std::array<replaced_time_source, max_replaced_sources> replaced{};
  std::size_t replaced_count = 0; // newest first
  vtr::ntp::pool_stats pool{};
  std::optional<wall_time> now; // the clock's reading as the status was taken
};

// The disciplined clock (the header comment). Neither copied nor moved: the service and the
// router refer to it.
class wall_clock {
public:
  // The host's raw monotonic clock in nanoseconds (the executor's timer clock).
  using raw_fn = std::int64_t (*)(const void* ctx) noexcept;
  // What the service gives a status page and Retry-After.
  struct service_hooks {
    void (*status)(const void* ctx, time_status& out) noexcept = nullptr;
    std::uint32_t (*next_poll_s)(const void* ctx) noexcept = nullptr;
    // The clock's stability, with web::stability only (decision 0116 item 6).
    void (*stability)(const void* ctx, clock_stability& out) noexcept = nullptr;
  };

  // `raw` read with `raw_ctx`; `leaps` must outlive the clock. `holdover_s`: how long after
  // the last adjustment the time is `synchronized`.
  wall_clock(raw_fn raw, const void* raw_ctx, const timebase::leap_table& leaps,
             std::uint32_t holdover_s) noexcept;
  wall_clock(const wall_clock&) = delete;
  wall_clock& operator=(const wall_clock&) = delete;

  // The time now with its quality (the header comment), or nullopt with neither a seed nor
  // an adjustment.
  [[nodiscard]] std::optional<wall_time> now() const noexcept;
  // The date_source the router reads: whole seconds of now() once NTP set the clock
  // (synchronized or past_holdover); nullopt before, the RTC's time included.
  [[nodiscard]] std::optional<std::int64_t> unix_time() const noexcept;
  // The service's state (an empty one, `name` nullptr, before the host sets its hooks).
  [[nodiscard]] time_status status() const noexcept;
  // Seconds until the service's next request, at least 1: a 503's Retry-After.
  [[nodiscard]] std::uint32_t next_poll_s() const noexcept;
  // The service's stability record into `out` (<vtr/web/stability.hpp>); false, with `out`
  // unchanged, when the host runs no record (no web::stability).
  bool stability(clock_stability& out) const noexcept {
    if (hooks_ == nullptr || hooks_->stability == nullptr)
      return false;
    hooks_->stability(hooks_ctx_, out);
    return true;
  }

  // For the host's NTP service only:
  // The disciplined clock as TAI: what the full client reads (ntp's tai_clock).
  [[nodiscard]] vtr::ntp::instant tai_now() const noexcept { return steer_.at(raw_tai()); }
  // Applies a step or slew (held and refused ones change nothing), with the clock's offset
  // after it (the engine's system offset: the combined offset, less the step when it
  // stepped), which readings carry, and the service's stratum and leap indicator.
  void adjust(const vtr::ntp::adjustment& change, double offset, std::uint8_t stratum,
              std::uint8_t leap) noexcept;
  // Starts the clock at `unix_s` (UTC seconds since 1970, from the host's real-time clock)
  // instead of at the leap table's last change, so the service's first adjustment is small;
  // from then until that adjustment now() gives this time as `rtc`. Taken only before the
  // first adjustment and for a plausible time, from the leap table's last change to 2^31 s
  // after it (NTP's era is resolved about the clock); false, with nothing changed,
  // otherwise.
  bool seed(std::int64_t unix_s) noexcept;
  // The service's hooks, read with `ctx`; both must outlive the clock.
  void set_service(const service_hooks* hooks, const void* ctx) noexcept {
    hooks_ = hooks;
    hooks_ctx_ = ctx;
  }

private:
  [[nodiscard]] vtr::ntp::instant raw_tai() const noexcept;

  raw_fn raw_;
  const void* raw_ctx_;
  const timebase::leap_table* leaps_;
  vtr::ntp::instant epoch_; // the raw clock's zero, as TAI; seed moves it
  std::int64_t holdover_ns_;
  vtr::ntp::steered_clock steer_;
  const service_hooks* hooks_ = nullptr;
  const void* hooks_ctx_ = nullptr;
  // The last step or slew: when (raw ns), its offset, the stratum and leap then. `synced`:
  // one has been applied (adjust sets it); `seeded`: seed took an RTC's time (any
  // combination: synced_ decides the quality once set).
  bool synced_ = false;
  bool seeded_ = false;
  std::int64_t adjusted_ns_ = 0;
  double offset_ = 0.0;
  std::uint8_t stratum_ = 16, leap_ = 3;
};

} // namespace vtr::web
