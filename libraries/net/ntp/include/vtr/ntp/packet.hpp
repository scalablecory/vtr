// The NTPv4 wire format (RFC 5905) as SNTP uses it (RFC 4330): timestamps and their
// conversions, the 48-byte header and its codec, and the clock concept the client and the
// server share. The client is in client.hpp, the server in server.hpp; ntp.hpp includes
// all three.
//
// Time is timebase's (decision 0032): TAI as an exact Q64.64 `timebase::instant`. NTP
// timestamps count UTC, so conversions go through a `timebase::leap_table`: during an
// inserted second they repeat 23:59:59, as NTP does. A timestamp's era comes from
// `timebase::unwrap` about a recent time (the client's own clock), not RFC 4330 3's
// high-bit rule; offsets and delays are exact durations.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/timebase/fixed.hpp>
#include <vtr/timebase/timescale.hpp>

namespace vtr::ntp {

using timebase::duration;
using timebase::instant;
using timebase::leap_table;

inline constexpr std::uint16_t port = 123;
inline constexpr std::size_t packet_size = 48; // the header; extension fields and a MAC may follow

// A 64-bit NTP timestamp: UTC seconds since 1900 modulo 2^32 (the era is not sent) and a
// 32-bit binary fraction.
struct timestamp {
  std::uint32_t seconds = 0, fraction = 0;
  [[nodiscard]] constexpr std::uint64_t raw() const noexcept {
    return std::uint64_t{seconds} << 32 | fraction;
  }
  [[nodiscard]] constexpr bool zero() const noexcept { return raw() == 0; }
  friend constexpr bool operator==(timestamp, timestamp) noexcept = default;
  static constexpr timestamp from_raw(std::uint64_t r) noexcept {
    return {static_cast<std::uint32_t>(r >> 32), static_cast<std::uint32_t>(r)};
  }
};

// NTP seconds of 1970-01-01 00:00:00 UTC.
inline constexpr std::int64_t unix_epoch = 2'208'988'800;

// A TAI instant as an NTP timestamp (rounded to the nearest 2^-32 s); nullopt before 1972,
// where the leap table has no UTC.
constexpr std::optional<timestamp> to_timestamp(instant t, const leap_table& leaps) noexcept {
  const auto u = leaps.to_utc(t);
  if (!u)
    return std::nullopt;
  const timebase::q64 v =
      (timebase::q64(u->posix + unix_epoch) << 64) + timebase::q64(wide::UInt<128>(u->fraction));
  const auto fixed = timebase::to_binary_fixed<32>(v);
  return timestamp::from_raw(fixed.u.low64()); // modulo 2^64: the era is dropped
}

// An NTP timestamp as a TAI instant, its era the one nearest `pivot` (a recent time: within
// 68 years). nullopt when the pivot or the result is before 1972.
constexpr std::optional<instant> to_instant(timestamp ts, instant pivot,
                                            const leap_table& leaps) noexcept {
  const auto p = leaps.to_utc(pivot);
  if (!p)
    return std::nullopt;
  const std::int64_t s = timebase::unwrap(ts.seconds, 32, p->posix + unix_epoch);
  const auto t =
      leaps.to_tai(timebase::utc_time{s - unix_epoch, std::uint64_t{ts.fraction} << 32, false});
  if (!t)
    return std::nullopt;
  return *t;
}

// A duration in NTP's short format (16.16 s), saturating at 0 and the largest value.
constexpr std::uint32_t to_short(duration d) noexcept {
  const auto f = timebase::to_binary_fixed<16>(d.v);
  if (f < timebase::q64(0))
    return 0;
  if (f > timebase::q64(std::int64_t{0xffff'ffff}))
    return 0xffff'ffffu;
  return static_cast<std::uint32_t>(f.u.low64());
}
constexpr duration from_short(std::uint32_t s) noexcept {
  return duration::from_q64(timebase::from_binary_fixed<16>(timebase::q64(std::int64_t{s})));
}

enum class mode : std::uint8_t { client = 3, server = 4, broadcast = 5 };

// Kiss codes (RFC 5905 7.4), carried as the reference ID.
constexpr std::uint32_t code(const char (&c)[5]) noexcept {
  return std::uint32_t{static_cast<unsigned char>(c[0])} << 24 |
         std::uint32_t{static_cast<unsigned char>(c[1])} << 16 |
         std::uint32_t{static_cast<unsigned char>(c[2])} << 8 | static_cast<unsigned char>(c[3]);
}
inline constexpr std::uint32_t rate_code = code("RATE"), deny_code = code("DENY"),
                               rstr_code = code("RSTR");

struct packet {
  std::uint8_t leap = 0; // 1: a second is inserted at the end of the day, 2: deleted,
                         // 3: the clock is not synchronized
  std::uint8_t version = 4;
  std::uint8_t mode = 3;
  std::uint8_t stratum = 0; // 0 in a server reply: kiss-o'-death
  std::int8_t poll = 0, precision = 0;
  std::uint32_t root_delay = 0, root_dispersion = 0; // short format, 16.16 s
  std::uint32_t reference_id = 0;
  timestamp reference{}, origin{}, receive{}, transmit{};
};

namespace detail {
constexpr std::uint32_t load32(const std::byte* p) noexcept {
  return std::uint32_t{std::to_integer<std::uint8_t>(p[0])} << 24 |
         std::uint32_t{std::to_integer<std::uint8_t>(p[1])} << 16 |
         std::uint32_t{std::to_integer<std::uint8_t>(p[2])} << 8 |
         std::to_integer<std::uint8_t>(p[3]);
}
constexpr void store32(std::byte* p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::byte>(v >> 24);
  p[1] = static_cast<std::byte>(v >> 16);
  p[2] = static_cast<std::byte>(v >> 8);
  p[3] = static_cast<std::byte>(v);
}
} // namespace detail

// The header into `out`: packet_size bytes, or 0 when `out` is shorter.
constexpr std::size_t encode(const packet& p, std::span<std::byte> out) noexcept {
  if (out.size() < packet_size)
    return 0;
  out[0] = static_cast<std::byte>((p.leap & 3) << 6 | (p.version & 7) << 3 | (p.mode & 7));
  out[1] = static_cast<std::byte>(p.stratum);
  out[2] = static_cast<std::byte>(p.poll);
  out[3] = static_cast<std::byte>(p.precision);
  detail::store32(&out[4], p.root_delay);
  detail::store32(&out[8], p.root_dispersion);
  detail::store32(&out[12], p.reference_id);
  std::size_t at = 16;
  for (const timestamp& t : {p.reference, p.origin, p.receive, p.transmit}) {
    detail::store32(&out[at], t.seconds);
    detail::store32(&out[at + 4], t.fraction);
    at += 8;
  }
  return packet_size;
}

// The header of a datagram; nullopt when shorter than one. What follows it (extension
// fields, a MAC) is ignored: SNTP does not use them.
constexpr std::optional<packet> decode(std::span<const std::byte> in) noexcept {
  if (in.size() < packet_size)
    return std::nullopt;
  packet p;
  const auto b0 = std::to_integer<std::uint8_t>(in[0]);
  p.leap = static_cast<std::uint8_t>(b0 >> 6);
  p.version = static_cast<std::uint8_t>((b0 >> 3) & 7);
  p.mode = static_cast<std::uint8_t>(b0 & 7);
  p.stratum = std::to_integer<std::uint8_t>(in[1]);
  p.poll = static_cast<std::int8_t>(std::to_integer<std::uint8_t>(in[2]));
  p.precision = static_cast<std::int8_t>(std::to_integer<std::uint8_t>(in[3]));
  p.root_delay = detail::load32(&in[4]);
  p.root_dispersion = detail::load32(&in[8]);
  p.reference_id = detail::load32(&in[12]);
  std::size_t at = 16;
  for (timestamp* t : {&p.reference, &p.origin, &p.receive, &p.transmit}) {
    *t = {detail::load32(&in[at]), detail::load32(&in[at + 4])};
    at += 8;
  }
  return p;
}

// The composition's clock: TAI now (a host converts its UTC clock with its leap table).
template <class C>
concept tai_clock = requires(C& c) {
  { c.tai_now() } -> std::same_as<instant>;
};

} // namespace vtr::ntp
