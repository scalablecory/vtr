// Payload codecs for every frame type but `config` (config.hpp). The byte layouts are the
// tables of "Payload layouts" in design/hardware/gpsdo-hat-protocol.md; every field is
// fixed-width little-endian, every list has an explicit count.
//
// For each payload type T: `encode(out, t)` writes the payload into `out` and returns its
// size; `decode(in, t)` reads a whole payload. Both refuse a value outside its field's
// range (bad_value) and a count over its maximum (bad_count); decode also refuses a count
// the remaining length disagrees with (bad_count), a payload that ends inside a field
// (truncated) and bytes after the last field (trailing). On failure decode leaves `t` in
// an unspecified but valid state. `encode_frame(out, seq, t)` writes a whole frame of
// T::type.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/hatproto/detail/cursor.hpp>
#include <vtr/hatproto/error.hpp>
#include <vtr/hatproto/frame.hpp>

namespace vtr::hatproto {

// Units (the document's "Units"): offsets and phases in scaled nanoseconds (2^-16 ns,
// signed 64-bit), fractional frequency in 2^-64 (signed 64-bit), uncertainties unsigned
// in the unit of their value, time of day in TAI seconds since 1970-01-01 TAI.
using scaled_ns = std::int64_t;
inline constexpr scaled_ns scaled_ns_per_ns = 65536;
inline constexpr scaled_ns scaled_ns_per_second = 1'000'000'000LL * 65536;

enum class mode : std::uint8_t { warm_up = 0, acquire = 1, lock = 2, holdover = 3, recovery = 4 };

constexpr bool valid(mode m) noexcept { return static_cast<std::uint8_t>(m) <= 4; }

struct version_triple {
  std::uint16_t major = 0, minor = 0, patch = 0;
  friend constexpr bool operator==(const version_triple&, const version_triple&) = default;
};

// ---- hello (0x01, both directions) ----

namespace capability {
inline constexpr std::uint32_t cross = 1u << 0;        // the Pi clock is measured: `cross` frames
inline constexpr std::uint32_t marker = 1u << 1;       // marker edges are timestamped
inline constexpr std::uint32_t stability = 1u << 2;    // stability tables on request
inline constexpr std::uint32_t quantization = 1u << 3; // the receiver reports quantization error
inline constexpr std::uint32_t fw_update = 1u << 4;    // fw_begin .. fw_status
inline constexpr std::uint32_t gnss_bridge = 1u << 5;  // gnss_bridge
} // namespace capability

struct hello {
  static constexpr frame_type type = frame_type::hello;
  static constexpr std::size_t max_receiver_fw = 48;

  std::uint16_t board_revision = 0; // 0 from the Pi
  version_triple firmware;          // the HAT's firmware, or the Pi tool's version
  std::uint8_t slot = 0;            // the firmware slot running: 0 (A) or 1 (B); 0 from the Pi
  std::uint32_t capabilities = 0;   // capability:: bits; unknown bits are kept
  std::uint8_t receiver_fw_size = 0;
  std::array<char, max_receiver_fw> receiver_fw{}; // printable ASCII, 0x20 to 0x7e

  constexpr std::string_view receiver_firmware() const noexcept {
    return {receiver_fw.data(), receiver_fw_size};
  }
  // Sets receiver_fw; false (and nothing set) if over max_receiver_fw.
  constexpr bool set_receiver_firmware(std::string_view s) noexcept {
    if (s.size() > max_receiver_fw)
      return false;
    receiver_fw_size = static_cast<std::uint8_t>(s.size());
    for (std::size_t i = 0; i < s.size(); ++i)
      receiver_fw[i] = s[i];
    return true;
  }
};

// ---- epoch (0x10, HAT) ----

namespace edge {
inline constexpr std::uint8_t gnss = 1u << 0;     // the GNSS PPS edge was seen this second
inline constexpr std::uint8_t ocxo = 1u << 1;     // the OCXO PPS edge
inline constexpr std::uint8_t ensemble = 1u << 2; // the ensemble PPS edge
inline constexpr std::uint8_t all = gnss | ocxo | ensemble;
} // namespace edge

// Member ids the HAT uses; other values are carried unchanged.
namespace member_id {
inline constexpr std::uint8_t gnss = 0;
inline constexpr std::uint8_t ocxo = 1;
inline constexpr std::uint8_t pi_clock = 2;
inline constexpr std::uint8_t mcu_crystal = 3;
} // namespace member_id

struct member {
  std::uint8_t id = 0;
  bool present = false;
  scaled_ns phase = 0;                 // against ensemble time
  std::uint64_t phase_uncertainty = 0; // scaled ns, 1 sigma
  std::int64_t frequency = 0;          // fractional, 2^-64
  std::uint64_t frequency_uncertainty = 0;
  std::uint32_t weight = 0; // 2^-31: 0x80000000 is 1; at most 1
  friend constexpr bool operator==(const member&, const member&) = default;
};

inline constexpr std::uint32_t weight_one = 0x80000000u;

struct epoch {
  static constexpr frame_type type = frame_type::epoch;
  static constexpr std::size_t max_members = 8;
  static constexpr std::size_t member_size = 38;
  static constexpr std::size_t fixed_size = 43;

  std::int64_t tai_seconds = 0; // the second's label
  hatproto::mode mode = hatproto::mode::warm_up;
  std::uint8_t edges = 0;    // edge:: bits: which offsets below are meaningful
  scaled_ns gnss_offset = 0; // each PPS edge's offset from ensemble time
  scaled_ns ocxo_offset = 0;
  scaled_ns ensemble_offset = 0;
  std::uint64_t time_uncertainty = 0; // ensemble time against the timescale, scaled ns, 1 sigma
  std::uint8_t member_count = 0;
  std::array<member, max_members> members{};
};

// ---- cross (0x11, HAT) ----

// A Pi-clock reading: whole cycles since the HAT started counting and the fraction of
// the current cycle in 2^-32.
struct pi_count {
  std::uint64_t cycles = 0;
  std::uint32_t fraction = 0;
  friend constexpr bool operator==(const pi_count&, const pi_count&) = default;
};

struct marker {
  std::uint32_t seq = 0; // marker edges since start
  scaled_ns offset = 0;  // ensemble time of the edge after the frame's second, [0, 1 s)
  pi_count count;
  friend constexpr bool operator==(const marker&, const marker&) = default;
};

namespace cross_flag {
inline constexpr std::uint8_t ensemble = 1u << 0;  // ensemble_pps is meaningful
inline constexpr std::uint8_t gnss = 1u << 1;      // gnss_pps is meaningful
inline constexpr std::uint8_t frequency = 1u << 2; // pi_frequency is meaningful
inline constexpr std::uint8_t all = ensemble | gnss | frequency;
} // namespace cross_flag

struct cross {
  static constexpr frame_type type = frame_type::cross;
  static constexpr std::size_t max_markers = 8;
  static constexpr std::size_t marker_size = 24;
  static constexpr std::size_t fixed_size = 50;

  std::int64_t tai_seconds = 0;
  std::uint8_t flags = 0; // cross_flag:: bits
  pi_count ensemble_pps;
  pi_count gnss_pps;
  std::int64_t pi_frequency = 0; // the Pi clock against ensemble time, fractional, 2^-64
  std::uint64_t pi_frequency_uncertainty = 0;
  std::uint8_t marker_count = 0;
  std::array<marker, max_markers> markers{};
};

// ---- stability (0x12): the Pi's request and the HAT's table ----

enum class statistic : std::uint8_t { adev = 0, mdev = 1, hdev = 2, tdev = 3, totdev = 4 };

constexpr bool valid(statistic s) noexcept { return static_cast<std::uint8_t>(s) <= 4; }

struct stability_request {
  static constexpr frame_type type = frame_type::stability;
  std::uint8_t member = 0;
  hatproto::statistic statistic = hatproto::statistic::adev;
};

// One tau of a table. ADEV, MDEV, HDEV and TOTDEV are dimensionless, TDEV in seconds;
// the bounds are the confidence interval the HAT reports.
struct stability_point {
  std::uint64_t tau_ns = 0;               // > 0, increasing along the table
  double value = 0, lower = 0, upper = 0; // finite, 0 <= lower <= value <= upper
  friend constexpr bool operator==(const stability_point&, const stability_point&) = default;
};

struct stability_table {
  static constexpr frame_type type = frame_type::stability;
  static constexpr std::size_t max_points = 31;
  static constexpr std::size_t point_size = 32;
  static constexpr std::size_t fixed_size = 3;

  std::uint8_t member = 0;
  hatproto::statistic statistic = hatproto::statistic::adev;
  std::uint8_t point_count = 0;
  std::array<stability_point, max_points> points{};
};

// ---- receiver (0x13, HAT) ----

enum class survey_state : std::uint8_t { off = 0, surveying = 1, fixed = 2, failed = 3 };

namespace receiver_alarm {
inline constexpr std::uint32_t antenna_open = 1u << 0;
inline constexpr std::uint32_t antenna_short = 1u << 1;
inline constexpr std::uint32_t jamming = 1u << 2;
inline constexpr std::uint32_t spoofing = 1u << 3;
} // namespace receiver_alarm

struct receiver {
  static constexpr frame_type type = frame_type::receiver;
  static constexpr std::size_t size = 30;

  std::int64_t tai_seconds = 0;
  bool has_quantization = false;
  scaled_ns quantization = 0; // the next pulse's quantization error, if reported
  survey_state survey = survey_state::off;
  std::uint32_t survey_seconds = 0;     // time spent surveying
  std::uint32_t survey_accuracy_mm = 0; // the survey's position accuracy
  std::uint32_t alarms = 0;             // receiver_alarm:: bits; unknown bits are kept
};

// ---- firmware update (0x30 to 0x33) and gnss_bridge (0x40), Pi requests ----

struct fw_begin {
  static constexpr frame_type type = frame_type::fw_begin;
  static constexpr std::size_t size = 42;

  std::uint32_t image_size = 0; // > 0
  std::array<std::byte, 32> sha256{};
  version_triple version;
};

struct fw_chunk {
  static constexpr frame_type type = frame_type::fw_chunk;
  static constexpr std::size_t fixed_size = 6;
  static constexpr std::size_t max_data = max_payload - fixed_size; // 1018

  std::uint32_t offset = 0;
  std::span<const std::byte> data; // 1 to max_data bytes; decode points it into the payload
};

struct fw_commit {
  static constexpr frame_type type = frame_type::fw_commit;
};

struct fw_status_request {
  static constexpr frame_type type = frame_type::fw_status;
};

enum class fw_state : std::uint8_t {
  idle = 0,
  receiving = 1,
  verifying = 2,
  committed = 3,
  failed = 4
};
enum class fw_result : std::uint8_t {
  ok = 0,
  bad_size = 1,     // the chunks do not add up to fw_begin's size
  bad_hash = 2,     // SHA-256 mismatch
  flash_failed = 3, // a write or erase failed
  bad_offset = 4,   // a chunk outside the image or out of order
};

struct fw_status {
  static constexpr frame_type type = frame_type::fw_status;
  static constexpr std::size_t size = 6;

  fw_state state = fw_state::idle;
  std::uint32_t received = 0; // image bytes received
  fw_result result = fw_result::ok;
};

struct gnss_bridge {
  static constexpr frame_type type = frame_type::gnss_bridge;
  bool enter = false;         // enter (true) or leave the receiver update mode
  bool boot_download = false; // with the receiver held in its boot download mode
};

// ---- ack (0x7e) and error (0x7f), HAT replies ----

struct ack {
  static constexpr frame_type type = frame_type::ack;
  frame_type request{}; // the type of the request acknowledged
};

enum class fault : std::uint8_t {
  bad_crc = 1,
  unknown_type = 2,
  bad_argument = 3,
  busy = 4,
  update_failed = 5,
};

struct error_reply {
  static constexpr frame_type type = frame_type::error;
  hatproto::fault fault = hatproto::fault::bad_argument;
  frame_type request{};
};

// ---- codecs ----

namespace detail {

inline size_result finish(const writer& w) noexcept {
  if (w.failed())
    return std::unexpected(error::no_room);
  return w.size();
}

inline status finish(const reader& r) noexcept {
  if (r.failed())
    return std::unexpected(error::truncated);
  if (!r.at_end())
    return std::unexpected(error::trailing);
  return {};
}

inline void put(writer& w, const version_triple& v) noexcept {
  w.u16(v.major);
  w.u16(v.minor);
  w.u16(v.patch);
}

inline version_triple get_version(reader& r) noexcept {
  version_triple v;
  v.major = r.u16();
  v.minor = r.u16();
  v.patch = r.u16();
  return v;
}

constexpr bool printable(char c) noexcept { return c >= 0x20 && c <= 0x7e; }

// A list of `count` records of `record` bytes must fill the rest of the payload exactly.
inline status check_count(const reader& r, std::size_t count, std::size_t max,
                          std::size_t record) noexcept {
  if (r.failed())
    return std::unexpected(error::truncated);
  if (count > max || r.remaining() != count * record)
    return std::unexpected(error::bad_count);
  return {};
}

} // namespace detail

// hello

constexpr status check(const hello& h) noexcept {
  if (h.slot > 1)
    return std::unexpected(error::bad_value);
  if (h.receiver_fw_size > hello::max_receiver_fw)
    return std::unexpected(error::bad_count);
  for (std::size_t i = 0; i < h.receiver_fw_size; ++i)
    if (!detail::printable(h.receiver_fw[i]))
      return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const hello& h) noexcept {
  if (auto c = check(h); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u16(h.board_revision);
  detail::put(w, h.firmware);
  w.u8(h.slot);
  w.u32(h.capabilities);
  w.u8(h.receiver_fw_size);
  w.bytes(std::as_bytes(std::span(h.receiver_fw.data(), h.receiver_fw_size)));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, hello& h) noexcept {
  detail::reader r(in);
  h.board_revision = r.u16();
  h.firmware = detail::get_version(r);
  h.slot = r.u8();
  h.capabilities = r.u32();
  h.receiver_fw_size = r.u8();
  if (auto c = detail::check_count(r, h.receiver_fw_size, hello::max_receiver_fw, 1); !c)
    return c;
  const auto s = r.bytes(h.receiver_fw_size);
  for (std::size_t i = 0; i < s.size(); ++i)
    h.receiver_fw[i] = static_cast<char>(s[i]);
  if (auto c = detail::finish(r); !c)
    return c;
  return check(h);
}

// epoch

constexpr status check(const epoch& e) noexcept {
  if (!valid(e.mode) || (e.edges & ~edge::all) != 0)
    return std::unexpected(error::bad_value);
  if (e.member_count > epoch::max_members)
    return std::unexpected(error::bad_count);
  for (std::size_t i = 0; i < e.member_count; ++i)
    if (e.members[i].weight > weight_one)
      return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const epoch& e) noexcept {
  if (auto c = check(e); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.i64(e.tai_seconds);
  w.u8(static_cast<std::uint8_t>(e.mode));
  w.u8(e.edges);
  w.i64(e.gnss_offset);
  w.i64(e.ocxo_offset);
  w.i64(e.ensemble_offset);
  w.u64(e.time_uncertainty);
  w.u8(e.member_count);
  for (std::size_t i = 0; i < e.member_count; ++i) {
    const member& m = e.members[i];
    w.u8(m.id);
    w.u8(m.present ? 1 : 0);
    w.i64(m.phase);
    w.u64(m.phase_uncertainty);
    w.i64(m.frequency);
    w.u64(m.frequency_uncertainty);
    w.u32(m.weight);
  }
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, epoch& e) noexcept {
  detail::reader r(in);
  e.tai_seconds = r.i64();
  e.mode = static_cast<mode>(r.u8());
  e.edges = r.u8();
  e.gnss_offset = r.i64();
  e.ocxo_offset = r.i64();
  e.ensemble_offset = r.i64();
  e.time_uncertainty = r.u64();
  e.member_count = r.u8();
  if (auto c = detail::check_count(r, e.member_count, epoch::max_members, epoch::member_size); !c)
    return c;
  for (std::size_t i = 0; i < e.member_count; ++i) {
    member& m = e.members[i];
    m.id = r.u8();
    const std::uint8_t flags = r.u8();
    if (flags > 1)
      return std::unexpected(error::bad_value);
    m.present = flags != 0;
    m.phase = r.i64();
    m.phase_uncertainty = r.u64();
    m.frequency = r.i64();
    m.frequency_uncertainty = r.u64();
    m.weight = r.u32();
  }
  if (auto c = detail::finish(r); !c)
    return c;
  return check(e);
}

// cross

constexpr status check(const cross& x) noexcept {
  if ((x.flags & ~cross_flag::all) != 0)
    return std::unexpected(error::bad_value);
  if (x.marker_count > cross::max_markers)
    return std::unexpected(error::bad_count);
  for (std::size_t i = 0; i < x.marker_count; ++i)
    if (x.markers[i].offset < 0 || x.markers[i].offset >= scaled_ns_per_second)
      return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const cross& x) noexcept {
  if (auto c = check(x); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.i64(x.tai_seconds);
  w.u8(x.flags);
  w.u64(x.ensemble_pps.cycles);
  w.u32(x.ensemble_pps.fraction);
  w.u64(x.gnss_pps.cycles);
  w.u32(x.gnss_pps.fraction);
  w.i64(x.pi_frequency);
  w.u64(x.pi_frequency_uncertainty);
  w.u8(x.marker_count);
  for (std::size_t i = 0; i < x.marker_count; ++i) {
    const marker& m = x.markers[i];
    w.u32(m.seq);
    w.i64(m.offset);
    w.u64(m.count.cycles);
    w.u32(m.count.fraction);
  }
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, cross& x) noexcept {
  detail::reader r(in);
  x.tai_seconds = r.i64();
  x.flags = r.u8();
  x.ensemble_pps.cycles = r.u64();
  x.ensemble_pps.fraction = r.u32();
  x.gnss_pps.cycles = r.u64();
  x.gnss_pps.fraction = r.u32();
  x.pi_frequency = r.i64();
  x.pi_frequency_uncertainty = r.u64();
  x.marker_count = r.u8();
  if (auto c = detail::check_count(r, x.marker_count, cross::max_markers, cross::marker_size); !c)
    return c;
  for (std::size_t i = 0; i < x.marker_count; ++i) {
    marker& m = x.markers[i];
    m.seq = r.u32();
    m.offset = r.i64();
    m.count.cycles = r.u64();
    m.count.fraction = r.u32();
  }
  if (auto c = detail::finish(r); !c)
    return c;
  return check(x);
}

// stability

constexpr status check(const stability_request& s) noexcept {
  if (!valid(s.statistic))
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const stability_request& s) noexcept {
  if (auto c = check(s); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(s.member);
  w.u8(static_cast<std::uint8_t>(s.statistic));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, stability_request& s) noexcept {
  detail::reader r(in);
  s.member = r.u8();
  s.statistic = static_cast<statistic>(r.u8());
  if (auto c = detail::finish(r); !c)
    return c;
  return check(s);
}

constexpr status check(const stability_table& t) noexcept {
  if (!valid(t.statistic))
    return std::unexpected(error::bad_value);
  if (t.point_count > stability_table::max_points)
    return std::unexpected(error::bad_count);
  std::uint64_t last_tau = 0;
  for (std::size_t i = 0; i < t.point_count; ++i) {
    const stability_point& p = t.points[i];
    if (p.tau_ns <= last_tau || !detail::finite(p.value) || !detail::finite(p.lower) ||
        !detail::finite(p.upper) || !(p.lower >= 0) || !(p.lower <= p.value) ||
        !(p.value <= p.upper))
      return std::unexpected(error::bad_value);
    last_tau = p.tau_ns;
  }
  return {};
}

inline size_result encode(std::span<std::byte> out, const stability_table& t) noexcept {
  if (auto c = check(t); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(t.member);
  w.u8(static_cast<std::uint8_t>(t.statistic));
  w.u8(t.point_count);
  for (std::size_t i = 0; i < t.point_count; ++i) {
    const stability_point& p = t.points[i];
    w.u64(p.tau_ns);
    w.f64(p.value);
    w.f64(p.lower);
    w.f64(p.upper);
  }
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, stability_table& t) noexcept {
  detail::reader r(in);
  t.member = r.u8();
  t.statistic = static_cast<statistic>(r.u8());
  t.point_count = r.u8();
  if (auto c = detail::check_count(r, t.point_count, stability_table::max_points,
                                   stability_table::point_size);
      !c)
    return c;
  for (std::size_t i = 0; i < t.point_count; ++i) {
    stability_point& p = t.points[i];
    p.tau_ns = r.u64();
    p.value = r.f64();
    p.lower = r.f64();
    p.upper = r.f64();
  }
  if (auto c = detail::finish(r); !c)
    return c;
  return check(t);
}

// receiver

constexpr status check(const receiver& v) noexcept {
  if (static_cast<std::uint8_t>(v.survey) > 3)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const receiver& v) noexcept {
  if (auto c = check(v); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.i64(v.tai_seconds);
  w.u8(v.has_quantization ? 1 : 0);
  w.i64(v.quantization);
  w.u8(static_cast<std::uint8_t>(v.survey));
  w.u32(v.survey_seconds);
  w.u32(v.survey_accuracy_mm);
  w.u32(v.alarms);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, receiver& v) noexcept {
  detail::reader r(in);
  v.tai_seconds = r.i64();
  const std::uint8_t flags = r.u8();
  v.quantization = r.i64();
  v.survey = static_cast<survey_state>(r.u8());
  v.survey_seconds = r.u32();
  v.survey_accuracy_mm = r.u32();
  v.alarms = r.u32();
  if (auto c = detail::finish(r); !c)
    return c;
  if (flags > 1)
    return std::unexpected(error::bad_value);
  v.has_quantization = flags != 0;
  return check(v);
}

// fw_begin

constexpr status check(const fw_begin& b) noexcept {
  if (b.image_size == 0)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const fw_begin& b) noexcept {
  if (auto c = check(b); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u32(b.image_size);
  w.bytes(b.sha256);
  detail::put(w, b.version);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, fw_begin& b) noexcept {
  detail::reader r(in);
  b.image_size = r.u32();
  const auto h = r.bytes(32);
  for (std::size_t i = 0; i < h.size(); ++i)
    b.sha256[i] = h[i];
  b.version = detail::get_version(r);
  if (auto c = detail::finish(r); !c)
    return c;
  return check(b);
}

// fw_chunk

constexpr status check(const fw_chunk& c) noexcept {
  if (c.data.empty() || c.data.size() > fw_chunk::max_data)
    return std::unexpected(error::bad_count);
  return {};
}

inline size_result encode(std::span<std::byte> out, const fw_chunk& c) noexcept {
  if (auto k = check(c); !k)
    return std::unexpected(k.error());
  detail::writer w(out);
  w.u32(c.offset);
  w.u16(static_cast<std::uint16_t>(c.data.size()));
  w.bytes(c.data);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, fw_chunk& c) noexcept {
  detail::reader r(in);
  c.offset = r.u32();
  const std::uint16_t n = r.u16();
  if (auto k = detail::check_count(r, n, fw_chunk::max_data, 1); !k)
    return k;
  c.data = r.bytes(n);
  if (auto k = detail::finish(r); !k)
    return k;
  return check(c);
}

// The empty payloads: fw_commit and fw_status_request.

inline size_result encode(std::span<std::byte>, const fw_commit&) noexcept { return 0; }
inline status decode(std::span<const std::byte> in, fw_commit&) noexcept {
  return detail::finish(detail::reader(in));
}
inline size_result encode(std::span<std::byte>, const fw_status_request&) noexcept { return 0; }
inline status decode(std::span<const std::byte> in, fw_status_request&) noexcept {
  return detail::finish(detail::reader(in));
}

// fw_status

constexpr status check(const fw_status& s) noexcept {
  if (static_cast<std::uint8_t>(s.state) > 4 || static_cast<std::uint8_t>(s.result) > 4)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const fw_status& s) noexcept {
  if (auto c = check(s); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(static_cast<std::uint8_t>(s.state));
  w.u32(s.received);
  w.u8(static_cast<std::uint8_t>(s.result));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, fw_status& s) noexcept {
  detail::reader r(in);
  s.state = static_cast<fw_state>(r.u8());
  s.received = r.u32();
  s.result = static_cast<fw_result>(r.u8());
  if (auto c = detail::finish(r); !c)
    return c;
  return check(s);
}

// gnss_bridge

inline size_result encode(std::span<std::byte> out, const gnss_bridge& g) noexcept {
  detail::writer w(out);
  w.u8(g.enter ? 1 : 0);
  w.u8(g.boot_download ? 1 : 0);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, gnss_bridge& g) noexcept {
  detail::reader r(in);
  const std::uint8_t enter = r.u8();
  const std::uint8_t boot = r.u8();
  if (auto c = detail::finish(r); !c)
    return c;
  if (enter > 1 || boot > 1)
    return std::unexpected(error::bad_value);
  g.enter = enter != 0;
  g.boot_download = boot != 0;
  return {};
}

// ack

inline size_result encode(std::span<std::byte> out, const ack& a) noexcept {
  detail::writer w(out);
  w.u8(static_cast<std::uint8_t>(a.request));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, ack& a) noexcept {
  detail::reader r(in);
  a.request = static_cast<frame_type>(r.u8());
  return detail::finish(r);
}

// error

constexpr status check(const error_reply& e) noexcept {
  const auto f = static_cast<std::uint8_t>(e.fault);
  if (f < 1 || f > 5)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const error_reply& e) noexcept {
  if (auto c = check(e); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(static_cast<std::uint8_t>(e.fault));
  w.u8(static_cast<std::uint8_t>(e.request));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, error_reply& e) noexcept {
  detail::reader r(in);
  e.fault = static_cast<fault>(r.u8());
  e.request = static_cast<frame_type>(r.u8());
  if (auto c = detail::finish(r); !c)
    return c;
  return check(e);
}

// A whole frame of M::type carrying `m`, written into `out`.
template <class M>
size_result encode_frame(std::span<std::byte> out, std::uint16_t seq, const M& m) noexcept {
  if (out.size() < header_size + crc_size)
    return std::unexpected(error::no_room);
  const std::size_t room = out.size() - header_size - crc_size;
  const auto n = encode(out.subspan(header_size, room < max_payload ? room : max_payload), m);
  if (!n)
    return n;
  return seal_frame(out, M::type, seq, *n);
}

} // namespace vtr::hatproto
