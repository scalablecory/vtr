// Which C++ types stand for which of PostgreSQL's, on their way there and back.
//
//   C++                               to the server            from the server
//   bool                              boolean                  boolean
//   short, int, long, long long       smallint, integer,       the same, or a smaller one
//                                     bigint (by its size)
//   double, float                     double precision, real   the same; real into double too
//   std::string_view (std::string)    any type, by its text    text, varchar, char, name, an
//                                                              enumeration, json, jsonb
//   std::span<const std::byte>        bytea                    bytea
//   timebase::utc_time                timestamptz              timestamptz
//   std::span<const int> and of the   integer[] and so on      -
//     others above but bytes and times
//   std::optional<any of these>       the same, or NULL        the same, or NULL
//
// A text goes as text, and the server reads it as whatever type stands there: a uuid, a date or a
// numeric is sent as its text. In an answer such a column is refused at its first use; ask for
// its text in the statement, `id::text`. So is sum() of bigint, which is a numeric:
// `sum(points)::bigint`. A text and bytes of an answer look into it.
//
// Of a type that somebody made and that is no enumeration, ask for the text too: its own form
// would pass for one here.
//
// PostgreSQL has no unsigned integers, so they do not compile here. A time has microseconds
// there; what is finer is cut off. `infinity` is no time here and refused as a wrong value.
#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/core/endian.hpp>
#include <vtr/postgres/message.hpp>
#include <vtr/timebase/timescale.hpp>

namespace vtr::postgres {

// The numbers of the types (OID) that this client knows, from the server's catalog pg_type,
// where they are the same in every database.
namespace type_number {
inline constexpr std::uint32_t any = 0; // the server finds out from the statement
inline constexpr std::uint32_t boolean = 16;
inline constexpr std::uint32_t bytea = 17;
inline constexpr std::uint32_t name = 19;
inline constexpr std::uint32_t int8 = 20;
inline constexpr std::uint32_t int2 = 21;
inline constexpr std::uint32_t int4 = 23;
inline constexpr std::uint32_t text = 25;
inline constexpr std::uint32_t json = 114;
inline constexpr std::uint32_t float4 = 700;
inline constexpr std::uint32_t float8 = 701;
inline constexpr std::uint32_t unknown = 705;
inline constexpr std::uint32_t bool_list = 1000;
inline constexpr std::uint32_t int2_list = 1005;
inline constexpr std::uint32_t int4_list = 1007;
inline constexpr std::uint32_t text_list = 1009;
inline constexpr std::uint32_t int8_list = 1016;
inline constexpr std::uint32_t float4_list = 1021;
inline constexpr std::uint32_t float8_list = 1022;
inline constexpr std::uint32_t bpchar = 1042;
inline constexpr std::uint32_t varchar = 1043;
inline constexpr std::uint32_t timestamptz = 1184;
inline constexpr std::uint32_t jsonb = 3802;
// Types that somebody made, enumerations among them, begin here.
inline constexpr std::uint32_t first_made = 16384;
} // namespace type_number

namespace detail {

// A value as it goes and comes: `wire<T>` has
//   number     its type's number for the server
//   binary     whether it goes in the binary form
//   size, put  of a value, on its way there
//   comes_from, fits, get   of a column's type, a value's bytes, and what they are
template <class T>
struct wire;

template <class T>
concept whole_number =
    std::signed_integral<T> && !std::same_as<T, char> && !std::same_as<T, wchar_t> &&
    (sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8);

template <class T>
struct wire_defaults {
  static constexpr bool binary = true;
  static constexpr bool may_be_null = false;
};

template <>
struct wire<bool> : wire_defaults<bool> {
  static constexpr std::uint32_t number = type_number::boolean,
                                 list_number = type_number::bool_list;
  static constexpr const char* name = "bool (boolean)";
  static constexpr std::size_t size(bool) noexcept { return 1; }
  static void put(message_writer& out, bool value) noexcept { out.byte(value ? 1 : 0); }
  static constexpr bool comes_from(std::uint32_t type) noexcept { return type == number; }
  static constexpr bool fits(std::span<const std::byte> bytes) noexcept {
    return bytes.size() == 1;
  }
  static constexpr bool get(std::span<const std::byte> bytes) noexcept {
    return bytes[0] != std::byte{0};
  }
};

template <whole_number T>
struct wire<T> : wire_defaults<T> {
  static constexpr std::uint32_t number = sizeof(T) == 2   ? type_number::int2
                                          : sizeof(T) == 4 ? type_number::int4
                                                           : type_number::int8;
  static constexpr std::uint32_t list_number = sizeof(T) == 2   ? type_number::int2_list
                                               : sizeof(T) == 4 ? type_number::int4_list
                                                                : type_number::int8_list;
  static constexpr const char* name = sizeof(T) == 2   ? "an integer of 16 bits (smallint)"
                                      : sizeof(T) == 4 ? "an integer of 32 bits (integer)"
                                                       : "an integer of 64 bits (bigint)";
  static constexpr std::size_t size(T) noexcept { return sizeof(T); }
  static void put(message_writer& out, T value) noexcept {
    if constexpr (sizeof(T) == 2)
      out.two(static_cast<std::uint16_t>(value));
    else if constexpr (sizeof(T) == 4)
      out.four(static_cast<std::uint32_t>(value));
    else
      out.eight(static_cast<std::uint64_t>(value));
  }
  static constexpr bool comes_from(std::uint32_t type) noexcept {
    return type == type_number::int2 || (type == type_number::int4 && sizeof(T) >= 4) ||
           (type == type_number::int8 && sizeof(T) == 8);
  }
  static constexpr bool fits(std::span<const std::byte> bytes) noexcept {
    return bytes.size() <= sizeof(T) &&
           (bytes.size() == 2 || bytes.size() == 4 || bytes.size() == 8);
  }
  static constexpr T get(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() == 2)
      return static_cast<std::int16_t>(load_be16(bytes.data()));
    if constexpr (sizeof(T) >= 4)
      if (bytes.size() == 4)
        return static_cast<std::int32_t>(load_be32(bytes.data()));
    if constexpr (sizeof(T) == 8)
      return static_cast<T>(load_be64(bytes.data()));
    return 0;
  }
};

template <class T>
  requires std::same_as<T, float> || std::same_as<T, double>
struct wire<T> : wire_defaults<T> {
  static constexpr bool wide = sizeof(T) == 8;
  static constexpr std::uint32_t number = wide ? type_number::float8 : type_number::float4;
  static constexpr std::uint32_t list_number =
      wide ? type_number::float8_list : type_number::float4_list;
  static constexpr const char* name = wide ? "double (double precision)" : "float (real)";
  static constexpr std::size_t size(T) noexcept { return sizeof(T); }
  static void put(message_writer& out, T value) noexcept {
    if constexpr (wide)
      out.eight(std::bit_cast<std::uint64_t>(value));
    else
      out.four(std::bit_cast<std::uint32_t>(value));
  }
  static constexpr bool comes_from(std::uint32_t type) noexcept {
    return type == type_number::float4 || (wide && type == type_number::float8);
  }
  static constexpr bool fits(std::span<const std::byte> bytes) noexcept {
    return bytes.size() == 4 || (wide && bytes.size() == 8);
  }
  static constexpr T get(std::span<const std::byte> bytes) noexcept {
    if constexpr (wide)
      if (bytes.size() == 8)
        return std::bit_cast<double>(load_be64(bytes.data()));
    return std::bit_cast<float>(load_be32(bytes.data()));
  }
};

template <>
struct wire<std::string_view> : wire_defaults<std::string_view> {
  static constexpr std::uint32_t number = type_number::any, list_number = type_number::text_list;
  static constexpr bool binary = false;
  static constexpr const char* name = "a text";
  static constexpr std::size_t size(std::string_view value) noexcept { return value.size(); }
  static void put(message_writer& out, std::string_view value) noexcept { out.bytes(value); }
  static constexpr bool comes_from(std::uint32_t type) noexcept {
    // An enumeration's value comes as its name. Of other types that somebody made the server's
    // binary form comes, which need not be a text: who wants that writes `::text`.
    using namespace type_number;
    return type == text || type == varchar || type == bpchar || type == type_number::name ||
           type == json || type == jsonb || type == unknown || type >= first_made;
  }
  static constexpr bool fits(std::span<const std::byte>) noexcept { return true; }
  static std::string_view get(std::span<const std::byte> bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
  }
};

template <>
struct wire<std::span<const std::byte>> : wire_defaults<std::span<const std::byte>> {
  static constexpr std::uint32_t number = type_number::bytea;
  static constexpr const char* name = "bytes (bytea)";
  static constexpr std::size_t size(std::span<const std::byte> value) noexcept {
    return value.size();
  }
  static void put(message_writer& out, std::span<const std::byte> value) noexcept {
    out.bytes(value);
  }
  static constexpr bool comes_from(std::uint32_t type) noexcept { return type == number; }
  static constexpr bool fits(std::span<const std::byte>) noexcept { return true; }
  static constexpr std::span<const std::byte> get(std::span<const std::byte> bytes) noexcept {
    return bytes;
  }
};

// Microseconds since the year 2000 began, by a clock without leap seconds, as utc_time's is.
template <>
struct wire<timebase::utc_time> : wire_defaults<timebase::utc_time> {
  static constexpr std::uint32_t number = type_number::timestamptz;
  static constexpr const char* name = "timebase::utc_time (timestamptz)";
  static constexpr std::int64_t year_2000 = 946'684'800; // in POSIX seconds
  static constexpr std::int64_t micros = 1'000'000;
  // What the server's 64 bits hold on both sides, less than its two infinities.
  static constexpr std::int64_t furthest = std::numeric_limits<std::int64_t>::max() / micros - 1;

  static constexpr std::size_t size(const timebase::utc_time&) noexcept { return 8; }
  // A time too far for these 64 bits goes as the furthest that they hold, which the server
  // refuses as a wrong value: its years end at 294276.
  static void put(message_writer& out, const timebase::utc_time& value) noexcept {
    std::int64_t seconds = value.posix;
    if (seconds > year_2000 + furthest)
      seconds = year_2000 + furthest;
    if (seconds < year_2000 - furthest)
      seconds = year_2000 - furthest;
    const auto within = static_cast<std::int64_t>(((value.fraction >> 32) * micros) >> 32);
    out.eight(static_cast<std::uint64_t>((seconds - year_2000) * micros + within));
  }
  static constexpr bool comes_from(std::uint32_t type) noexcept { return type == number; }
  static constexpr bool fits(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() != 8)
      return false;
    const auto value = static_cast<std::int64_t>(load_be64(bytes.data()));
    return value != std::numeric_limits<std::int64_t>::max() &&
           value != std::numeric_limits<std::int64_t>::min();
  }
  static constexpr timebase::utc_time get(std::span<const std::byte> bytes) noexcept {
    const auto value = static_cast<std::int64_t>(load_be64(bytes.data()));
    std::int64_t seconds = value / micros, within = value % micros;
    if (within < 0) {
      within += micros;
      --seconds;
    }
    // The nearest fraction above, so that the same microsecond goes back.
    const std::uint64_t part = ((static_cast<std::uint64_t>(within) << 32) + micros - 1) / micros;
    return {seconds + year_2000, part << 32, false};
  }
};

template <class T>
struct wire<std::optional<T>> : wire<T> {
  static constexpr bool may_be_null = true;
  static constexpr std::size_t size(const std::optional<T>& value) noexcept {
    return value ? wire<T>::size(*value) : 0;
  }
  static void put(message_writer& out, const std::optional<T>& value) noexcept {
    if (value)
      wire<T>::put(out, *value);
  }
  static std::optional<T> get(std::span<const std::byte> bytes) noexcept {
    if (bytes.data() == nullptr)
      return std::nullopt;
    return wire<T>::get(bytes);
  }
};

// A value with its length in front; NULL is a length of -1 and nothing behind it.
template <class T>
void put_value(message_writer& out, const T& value) noexcept {
  if constexpr (wire<T>::may_be_null) {
    if (!value) {
      out.four(0xffff'ffff);
      return;
    }
  }
  out.four(static_cast<std::uint32_t>(wire<T>::size(value)));
  wire<T>::put(out, value);
}

// A list, in the form that array_recv takes: one dimension, whether it may have a NULL, its
// type, its length, and that it counts from 1.
template <class T>
  requires requires { wire<T>::list_number; }
struct wire<std::span<const T>> : wire_defaults<std::span<const T>> {
  static constexpr std::uint32_t number = wire<T>::list_number;
  static constexpr const char* name = "a list";
  static constexpr std::size_t size(std::span<const T> value) noexcept {
    std::size_t bytes = value.empty() ? 12 : 20;
    for (const T& one : value)
      bytes += 4 + wire<T>::size(one);
    return bytes;
  }
  static void put(message_writer& out, std::span<const T> value) noexcept {
    out.four(value.empty() ? 0 : 1);
    out.four(wire<T>::may_be_null ? 1 : 0); // whether there may be a NULL
    out.four(wire<T>::number == type_number::any ? type_number::text : wire<T>::number);
    if (value.empty())
      return;
    out.four(static_cast<std::uint32_t>(value.size()));
    out.four(1);
    for (const T& one : value)
      put_value(out, one);
  }
};

// A type that a column of an answer becomes, or a value of a call.
template <class T>
concept sendable = requires(message_writer& out, const T& value) { wire<T>::put(out, value); };
template <class T>
concept receivable = requires(std::span<const std::byte> bytes) { wire<T>::get(bytes); };

} // namespace detail

} // namespace vtr::postgres
