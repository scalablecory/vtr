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
#include <optional>
#include <span>
#include <string_view>
#include <vtr/hatproto/detail/cursor.hpp>
#include <vtr/hatproto/error.hpp>
#include <vtr/hatproto/frame.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::hatproto {

// Units (the document's "Units"): offsets and phases in scaled nanoseconds (2^-16 ns,
// signed 64-bit), fractional frequency in 2^-64 (signed 64-bit), uncertainties unsigned
// in the unit of their value, time of day in TAI seconds since 1970-01-01 TAI.
// The fields are what the wire has; the member functions say the same in units.
using scaled_ns = std::int64_t;
inline constexpr scaled_ns scaled_ns_per_ns = 65536;
inline constexpr scaled_ns scaled_ns_per_second = 1'000'000'000LL * 65536;

// A pulse `late` after the second (before it if negative), as a clock that gives it: one
// that is behind gives its pulse late.
constexpr timebase::offset pulse_at(scaled_ns late) noexcept {
  return timebase::behind(timebase::ns(static_cast<double>(late) / 65536));
}
// The wire has one standard deviation, which the truth exceeds one time in three. This is
// twice that, which it exceeds one time in twenty.
constexpr timebase::fine_duration nineteen_in_twenty(std::uint64_t sigma) noexcept {
  return timebase::ns(2 * static_cast<double>(sigma) / 65536);
}

enum class mode : std::uint8_t { warm_up = 0, acquire = 1, lock = 2, holdover = 3, recovery = 4 };

constexpr bool valid(mode m) noexcept { return static_cast<std::uint8_t>(m) <= 4; }

// What the board's clock is doing, in words.
[[nodiscard]] constexpr const char* describe(mode now) noexcept;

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
  scaled_ns phase = 0;           // against ensemble time
  std::uint64_t phase_sigma = 0; // scaled ns, 1 sigma
  std::int64_t frequency = 0;    // fractional, 2^-64
  std::uint64_t frequency_sigma = 0;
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
  std::uint64_t time_sigma = 0; // ensemble time against the timescale, scaled ns, 1 sigma
  std::uint8_t member_count = 0;
  std::array<member, max_members> members{};

  // The second that this is about.
  [[nodiscard]] constexpr timebase::instant time() const noexcept {
    return timebase::instant::from_seconds(tai_seconds);
  }
  // How far off the board's time is at most, 19 times in 20, against the time of its GPS
  // receiver. The board does not know of an error that the receiver keeps for minutes.
  [[nodiscard]] constexpr timebase::fine_duration good_to() const noexcept {
    return nineteen_in_twenty(time_sigma);
  }
  // Each pulse against the board's time, behind if it came late: the receiver's, that of the
  // steered quartz, and that of the board's time itself. Nothing if it did not come.
  [[nodiscard]] constexpr std::optional<timebase::offset> gnss_pulse() const noexcept {
    return (edges & edge::gnss) != 0 ? std::optional(pulse_at(gnss_offset)) : std::nullopt;
  }
  [[nodiscard]] constexpr std::optional<timebase::offset> ocxo_pulse() const noexcept {
    return (edges & edge::ocxo) != 0 ? std::optional(pulse_at(ocxo_offset)) : std::nullopt;
  }
  [[nodiscard]] constexpr std::optional<timebase::offset> ensemble_pulse() const noexcept {
    return (edges & edge::ensemble) != 0 ? std::optional(pulse_at(ensemble_offset)) : std::nullopt;
  }
};

// ---- cross (0x11, HAT) ----

// A Pi-clock reading: whole cycles since the HAT started counting and the fraction of
// the current cycle in 2^-32.
struct pi_count {
  std::uint64_t cycles = 0;
  std::uint32_t fraction = 0;
  // The fraction in millionths, to the nearest, but never a whole cycle.
  [[nodiscard]] constexpr std::uint32_t millionths() const noexcept {
    const std::uint64_t nearest = (std::uint64_t{fraction} * 1'000'000 + (1ull << 31)) >> 32;
    return nearest < 1'000'000 ? static_cast<std::uint32_t>(nearest) : 999'999;
  }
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
  std::uint64_t pi_frequency_sigma = 0;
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

struct error_reply {
  static constexpr frame_type type = frame_type::error;
  hatproto::fault fault = hatproto::fault::bad_argument;
  frame_type request{};
};

// ---- codecs ----

namespace detail {

inline size_result finish(const writer& w) noexcept;

inline status finish(const reader& r) noexcept;

inline void put(writer& w, const version_triple& v) noexcept;

inline version_triple get_version(reader& r) noexcept;

constexpr bool printable(char c) noexcept { return c >= 0x20 && c <= 0x7e; }

// A list of `count` records of `record` bytes must fill the rest of the payload exactly.
inline status check_count(const reader& r, std::size_t count, std::size_t max,
                          std::size_t record) noexcept;

} // namespace detail

// hello

constexpr status check(const hello& h) noexcept;

inline size_result encode(std::span<std::byte> out, const hello& h) noexcept;

inline status decode(std::span<const std::byte> in, hello& h) noexcept;

// epoch

constexpr status check(const epoch& e) noexcept;

inline size_result encode(std::span<std::byte> out, const epoch& e) noexcept;

inline status decode(std::span<const std::byte> in, epoch& e) noexcept;

// cross

constexpr status check(const cross& x) noexcept;

inline size_result encode(std::span<std::byte> out, const cross& x) noexcept;

inline status decode(std::span<const std::byte> in, cross& x) noexcept;

// stability

constexpr status check(const stability_request& s) noexcept;

inline size_result encode(std::span<std::byte> out, const stability_request& s) noexcept;

inline status decode(std::span<const std::byte> in, stability_request& s) noexcept;

constexpr status check(const stability_table& t) noexcept;

inline size_result encode(std::span<std::byte> out, const stability_table& t) noexcept;

inline status decode(std::span<const std::byte> in, stability_table& t) noexcept;

// receiver

constexpr status check(const receiver& v) noexcept;

inline size_result encode(std::span<std::byte> out, const receiver& v) noexcept;

inline status decode(std::span<const std::byte> in, receiver& v) noexcept;

// fw_begin

constexpr status check(const fw_begin& b) noexcept;

inline size_result encode(std::span<std::byte> out, const fw_begin& b) noexcept;

inline status decode(std::span<const std::byte> in, fw_begin& b) noexcept;

// fw_chunk

constexpr status check(const fw_chunk& c) noexcept;

inline size_result encode(std::span<std::byte> out, const fw_chunk& c) noexcept;

inline status decode(std::span<const std::byte> in, fw_chunk& c) noexcept;

// The empty payloads: fw_commit and fw_status_request.

inline size_result encode(std::span<std::byte>, const fw_commit&) noexcept { return 0; }
inline status decode(std::span<const std::byte> in, fw_commit&) noexcept;
inline size_result encode(std::span<std::byte>, const fw_status_request&) noexcept { return 0; }
inline status decode(std::span<const std::byte> in, fw_status_request&) noexcept;

// fw_status

constexpr status check(const fw_status& s) noexcept;

inline size_result encode(std::span<std::byte> out, const fw_status& s) noexcept;

inline status decode(std::span<const std::byte> in, fw_status& s) noexcept;

// gnss_bridge

inline size_result encode(std::span<std::byte> out, const gnss_bridge& g) noexcept;

inline status decode(std::span<const std::byte> in, gnss_bridge& g) noexcept;

// ack

inline size_result encode(std::span<std::byte> out, const ack& a) noexcept;

inline status decode(std::span<const std::byte> in, ack& a) noexcept;

// error

constexpr status check(const error_reply& e) noexcept;

inline size_result encode(std::span<std::byte> out, const error_reply& e) noexcept;

inline status decode(std::span<const std::byte> in, error_reply& e) noexcept;

// A whole frame of M::type carrying `m`, written into `out`.
template <class M>
size_result encode_frame(std::span<std::byte> out, std::uint16_t seq, const M& m) noexcept;

} // namespace vtr::hatproto

#include <vtr/hatproto/detail/payloads_impl.hpp> // IWYU pragma: export
