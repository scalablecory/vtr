// The NTP clock as text: time_page.hpp.
#include <vtr/web/time_page.hpp>

#include <array>
#include <cstdint>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>

namespace vtr::web {
namespace {

constexpr std::int64_t ns_per_s = 1'000'000'000;

// Appends to a span, dropping what does not fit; `full` says something was dropped.
class writer {
public:
  explicit writer(std::span<char> out) noexcept : out_(out) {}

  void put(std::string_view text) noexcept {
    for (char c : text)
      put(c);
  }
  void put(char c) noexcept {
    if (used_ < out_.size())
      out_[used_++] = c;
    else
      full_ = true;
  }
  // `min_digits` is at most `charconv::max_integer_chars<std::uint64_t>`. Out of line:
  // inlined at each of the page's thirty calls, the conversion cost 15 KB of image.
  [[gnu::noinline]] void unsigned_number(std::uint64_t value, unsigned min_digits = 1) noexcept {
    char digits[charconv::max_integer_chars<std::uint64_t>];
    put(std::string_view(digits, charconv::format_integer(value, digits, min_digits)));
  }
  void signed_number(std::int64_t value) noexcept {
    if (value < 0)
      put('-');
    unsigned_number(value < 0 ? 0 - static_cast<std::uint64_t>(value)
                              : static_cast<std::uint64_t>(value));
  }
  // `value` with `decimals` places (at most 9), rounded half away from zero; `sign` puts
  // '+' before a positive one. Magnitudes past 9.2e9 are written as that bound.
  void fixed(double value, unsigned decimals, bool sign = false) noexcept {
    std::uint64_t scale = 1;
    for (unsigned i = 0; i < decimals; ++i)
      scale *= 10;
    const bool negative = value < 0.0;
    double magnitude = (negative ? -value : value) * static_cast<double>(scale) + 0.5;
    constexpr double bound = 9.2e18;
    if (!(magnitude < bound)) // also NaN
      magnitude = bound;
    const auto scaled = static_cast<std::uint64_t>(magnitude);
    if (negative && scaled != 0)
      put('-');
    else if (sign)
      put('+');
    unsigned_number(scaled / scale);
    if (decimals == 0)
      return;
    put('.');
    unsigned_number(scaled % scale, decimals);
  }
  void endpoint(const io::ipv6_endpoint& server) noexcept {
    std::array<char, io::ipv6_endpoint::text_max> text;
    put(std::string_view(text.data(), format_server(server, text)));
  }
  // Pads with spaces to column `at` of the current line (at least one space).
  void column(std::size_t line_start, std::size_t at) noexcept {
    do
      put(' ');
    while (used_ - line_start < at && !full_);
  }

  [[nodiscard]] std::size_t used() const noexcept { return used_; }
  [[nodiscard]] bool full() const noexcept { return full_; }
  [[nodiscard]] std::string_view text() const noexcept { return {out_.data(), used_}; }

private:
  std::span<char> out_;
  std::size_t used_ = 0;
  bool full_ = false;
};

// The civil date of `days` since 1970-01-01 (the proleptic Gregorian calendar).
struct civil {
  std::int64_t year;
  unsigned month, day;
};
civil civil_of(std::int64_t days) noexcept {
  days += 719468; // days from 0000-03-01 to 1970-01-01
  const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
  const auto doe = static_cast<std::uint64_t>(days - era * 146097);
  const std::uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const std::uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const std::uint64_t mp = (5 * doy + 2) / 153;
  const auto day = static_cast<unsigned>(doy - (153 * mp + 2) / 5 + 1);
  const auto month = static_cast<unsigned>(mp < 10 ? mp + 3 : mp - 9);
  const std::int64_t year = static_cast<std::int64_t>(yoe) + era * 400 + (month <= 2 ? 1 : 0);
  return {year, month, day};
}

void write_time(writer& out, std::int64_t unix_ns) noexcept {
  std::int64_t seconds = unix_ns / ns_per_s;
  std::int64_t ns = unix_ns % ns_per_s;
  if (ns < 0) {
    ns += ns_per_s;
    --seconds;
  }
  std::int64_t days = seconds / 86400;
  std::int64_t in_day = seconds % 86400;
  if (in_day < 0) {
    in_day += 86400;
    --days;
  }
  const civil date = civil_of(days);
  out.signed_number(date.year);
  out.put('-');
  out.unsigned_number(date.month, 2);
  out.put('-');
  out.unsigned_number(date.day, 2);
  out.put('T');
  out.unsigned_number(static_cast<std::uint64_t>(in_day / 3600), 2);
  out.put(':');
  out.unsigned_number(static_cast<std::uint64_t>(in_day / 60 % 60), 2);
  out.put(':');
  out.unsigned_number(static_cast<std::uint64_t>(in_day % 60), 2);
  out.put('.');
  out.unsigned_number(static_cast<std::uint64_t>(ns / 1'000'000), 3);
  out.put('Z');
}

// " (RTC, not synchronized)", " (NTP, stratum 2)" or " (NTP, past holdover)": where the
// reading's time comes from (wall_clock.hpp's time_quality).
void write_quality(writer& out, const wall_time& time) noexcept {
  switch (time.quality) {
  case time_quality::rtc:
    out.put(" (RTC, not synchronized)");
    return;
  case time_quality::synchronized:
    out.put(" (NTP, stratum ");
    out.unsigned_number(time.stratum);
    out.put(')');
    return;
  case time_quality::past_holdover:
    out.put(" (NTP, past holdover)");
    return;
  }
}

// A poll exponent as seconds ("64 s").
void write_poll(writer& out, std::int8_t poll) noexcept {
  if (poll < 0 || poll > 36) {
    out.put('-');
    return;
  }
  out.unsigned_number(std::uint64_t{1} << poll);
  out.put(" s");
}

// The reach register in octal, as ntpq and chrony print it.
void write_reach(writer& out, std::uint8_t reach) noexcept {
  out.unsigned_number(static_cast<std::uint64_t>(reach >> 6));
  out.unsigned_number(static_cast<std::uint64_t>((reach >> 3) & 7));
  out.unsigned_number(static_cast<std::uint64_t>(reach & 7));
}

void write_system(writer& out, const time_status& status) noexcept {
  const vtr::ntp::system_snapshot sys = clock_system(status);
  out.put("pool ");
  out.put(status.name);
  out.put(": ");
  out.unsigned_number(status.source_count);
  out.put(" of ");
  out.unsigned_number(status.wanted);
  // The clock's state, the one /now answers from (clock_system).
  out.put(" sources\nsynchronized ");
  if (sys.synchronized)
    out.put("yes");
  else if (status.now.has_value() && status.now->quality == time_quality::past_holdover)
    out.put("no, past holdover");
  else
    out.put("no");
  out.put("  stratum ");
  out.unsigned_number(sys.stratum);
  out.put("  leap ");
  out.unsigned_number(sys.leap);
  out.put("  poll ");
  write_poll(out, sys.poll);
  out.put("\noffset ");
  out.fixed(sys.offset, 6, true);
  out.put(" s  jitter ");
  out.fixed(sys.jitter, 6);
  out.put(" s  frequency ");
  out.fixed(sys.frequency * 1e6, 3, true);
  out.put(" ppm\nroot delay ");
  out.fixed(sys.root_delay, 6);
  out.put(" s  root dispersion ");
  out.fixed(sys.root_dispersion, 6);
  out.put(" s\nlast update ");
  if (sys.since_update) {
    out.fixed(*sys.since_update, 0);
    out.put(" s ago");
  } else {
    out.put("none");
  }
  out.put("  steps ");
  out.unsigned_number(sys.steps);
  out.put("  updates ");
  out.unsigned_number(sys.updates);
  out.put("\ntime ");
  if (status.now) {
    write_time(out, status.now->unix_ns);
    write_quality(out, *status.now);
  } else {
    out.put("not set");
  }
  out.put("\n\n");
}

// The source table's columns.
constexpr std::size_t state_at = 24, reach_at = 36, poll_at = 43, stratum_at = 51, offset_at = 59,
                      delay_at = 72, jitter_at = 83, kisses_at = 94, added_at = 101;

void write_sources(writer& out, const time_status& status) noexcept {
  std::size_t start = out.used();
  out.put("source");
  out.column(start, state_at);
  out.put("state");
  out.column(start, reach_at);
  out.put("reach");
  out.column(start, poll_at);
  out.put("poll");
  out.column(start, stratum_at);
  out.put("stratum");
  out.column(start, offset_at);
  out.put("offset (s)");
  out.column(start, delay_at);
  out.put("delay (s)");
  out.column(start, jitter_at);
  out.put("jitter (s)");
  out.column(start, kisses_at);
  out.put("kisses");
  out.column(start, added_at);
  out.put("added\n");
  for (std::size_t i = 0; i < status.source_count; ++i) {
    const time_source& row = status.sources[i];
    start = out.used();
    out.endpoint(row.server);
    out.column(start, state_at);
    out.put(vtr::ntp::name(row.state.state));
    out.column(start, reach_at);
    write_reach(out, row.state.reach);
    out.column(start, poll_at);
    write_poll(out, row.state.poll); // a RATE kiss lengthens it
    out.column(start, stratum_at);
    out.unsigned_number(row.state.stratum);
    out.column(start, offset_at);
    if (row.state.has_sample) {
      out.fixed(row.state.offset, 6, true);
      out.column(start, delay_at);
      out.fixed(row.state.delay, 6);
      out.column(start, jitter_at);
      out.fixed(row.state.jitter, 6);
    } else {
      out.put('-');
      out.column(start, delay_at);
      out.put('-');
      out.column(start, jitter_at);
      out.put('-');
    }
    out.column(start, kisses_at);
    out.unsigned_number(row.state.kisses);
    out.column(start, added_at);
    out.fixed(row.since_added, 0);
    out.put(" s ago\n");
  }
}

void write_pool(writer& out, const time_status& status) noexcept {
  if (status.replaced_count != 0)
    out.put("\nreplaced\n");
  for (std::size_t i = 0; i < status.replaced_count; ++i) {
    const replaced_time_source& row = status.replaced[i];
    const std::size_t start = out.used();
    out.endpoint(row.server);
    out.column(start, state_at);
    out.put(vtr::ntp::name(row.why));
    out.column(start, reach_at);
    out.fixed(row.ago, 0);
    out.put(" s ago\n");
  }
  const vtr::ntp::pool_stats& pool = status.pool;
  out.put("\nlookups ");
  out.unsigned_number(pool.lookups);
  out.put("  failed ");
  out.unsigned_number(pool.lookup_failures);
  out.put("  added ");
  out.unsigned_number(pool.added);
  out.put("  replaced ");
  out.unsigned_number(pool.replaced_unreachable);
  out.put(" unreachable, ");
  out.unsigned_number(pool.replaced_refused);
  out.put(" refused, ");
  out.unsigned_number(pool.replaced_unselected);
  out.put(" unselected\nduplicates ");
  out.unsigned_number(pool.duplicates);
  out.put("  held out ");
  out.unsigned_number(pool.held_out);
  out.put("  short answers ");
  out.unsigned_number(pool.short_answers);
  out.put('\n');
}

// `bytes` of the request's arena. A full arena is a sizing fault of the host (its handler
// room), not a wait: thrown, so the router answers 500 rather than 200 with no body.
std::span<char> from_arena(arena& scratch, std::size_t bytes) {
  auto* at = static_cast<char*>(scratch.allocate(bytes, 1));
  if (at == nullptr)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  return {at, bytes};
}

} // namespace

std::size_t format_server(const io::ipv6_endpoint& server,
                          std::span<char, io::ipv6_endpoint::text_max> out) noexcept {
  return server.is_v4() ? io::format(server.v4(), out.data()) : io::format(server, out.data());
}

std::string_view format_time(const wall_time& time, std::span<char> out) noexcept {
  writer text(out);
  write_time(text, time.unix_ns);
  write_quality(text, time);
  text.put('\n');
  return text.full() ? std::string_view{} : text.text();
}

std::string_view format_time(const wall_time& time, arena& scratch) {
  constexpr std::size_t room = 64; // an RTC reading's 49 bytes; a year past 9999 widens them
  return format_time(time, from_arena(scratch, room));
}

vtr::ntp::system_snapshot clock_system(const time_status& status) noexcept {
  vtr::ntp::system_snapshot sys = status.system;
  const bool set = status.now.has_value() && status.now->quality != time_quality::rtc;
  if (set && !sys.synchronized) {
    sys.stratum = status.now->stratum;
    sys.leap = status.now->leap;
  }
  sys.synchronized = status.now.has_value() && status.now->quality == time_quality::synchronized;
  return sys;
}

std::string_view format_status(const time_status& status, std::span<char> out) noexcept {
  writer text(out);
  if (status.name == nullptr) {
    text.put("no NTP service\n");
  } else {
    write_system(text, status);
    write_sources(text, status);
    write_pool(text, status);
  }
  if (!text.full())
    return text.text();
  const std::string_view cut = text.text();
  const std::size_t last = cut.rfind('\n');
  return last == std::string_view::npos ? std::string_view{} : cut.substr(0, last + 1);
}

std::string_view time_status_page(wall_clock& clock, arena& scratch) {
  return format_status(clock.status(), from_arena(scratch, time_page_max));
}

} // namespace vtr::web
