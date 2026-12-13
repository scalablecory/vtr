// The `config` frame (0x20, both directions): an operation and a list of key, length,
// value entries ("Payload layouts" in design/hardware/gpsdo-hat-protocol.md).
//
// decode() checks the framing of the whole list (count against the remaining length, each
// entry inside the payload, nothing after the last) and returns a view; next() walks it.
// apply() reads the keys this version knows into config_values and skips the others, so a
// newer peer can add keys without a new protocol version. config_writer builds the list.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/hatproto/detail/cursor.hpp>
#include <vtr/hatproto/error.hpp>
#include <vtr/hatproto/frame.hpp>

namespace vtr::hatproto {

enum class config_op : std::uint8_t {
  get = 0,    // Pi: the keys listed, with empty values; no entries asks for every key
  set = 1,    // Pi: set the keys listed
  values = 2, // HAT: the current values (the reply to get and to set)
  save = 3,   // Pi: write the running configuration to flash; no entries; answered by ack
};

inline constexpr std::size_t config_fixed_size = 2;   // op, entry count
inline constexpr std::size_t config_entry_header = 3; // key (2), length (1)
inline constexpr std::size_t max_config_entries = 255;
inline constexpr std::size_t max_config_value = 255;

struct config_entry {
  std::uint16_t key = 0;
  std::span<const std::byte> value;
};

// A decoded config payload; it borrows the payload bytes.
class config_frame {
public:
  static constexpr frame_type type = frame_type::config;

  config_op op() const noexcept { return op_; }
  std::size_t count() const noexcept { return count_; }

  // The entries in order. A cursor starts at the first entry.
  class cursor {
  public:
    // The next entry, or false at the end.
    bool next(config_entry& e) noexcept {
      if (left_ == 0)
        return false;
      e.key = load_le16(rest_.data());
      const std::size_t n = std::to_integer<std::size_t>(rest_[2]);
      e.value = rest_.subspan(config_entry_header, n);
      rest_ = rest_.subspan(config_entry_header + n);
      --left_;
      return true;
    }

  private:
    friend class config_frame;
    std::span<const std::byte> rest_;
    std::size_t left_ = 0;
  };

  cursor entries() const noexcept {
    cursor c;
    c.rest_ = entries_;
    c.left_ = count_;
    return c;
  }

  friend status decode(std::span<const std::byte> in, config_frame& f) noexcept;

private:
  config_op op_ = config_op::get;
  std::size_t count_ = 0;
  std::span<const std::byte> entries_;
};

inline status decode(std::span<const std::byte> in, config_frame& f) noexcept {
  if (in.size() < config_fixed_size)
    return std::unexpected(error::truncated);
  const auto op = std::to_integer<std::uint8_t>(in[0]);
  const std::size_t count = std::to_integer<std::size_t>(in[1]);
  if (op > 3)
    return std::unexpected(error::bad_value);
  // Walk the list: every entry header and value must lie inside the payload.
  std::span<const std::byte> rest = in.subspan(config_fixed_size);
  for (std::size_t i = 0; i < count; ++i) {
    if (rest.size() < config_entry_header)
      return std::unexpected(error::bad_count);
    const std::size_t n = std::to_integer<std::size_t>(rest[2]);
    if (rest.size() - config_entry_header < n)
      return std::unexpected(error::truncated);
    if (n != 0 && op == static_cast<std::uint8_t>(config_op::get))
      return std::unexpected(error::bad_value);
    rest = rest.subspan(config_entry_header + n);
  }
  if (!rest.empty())
    return std::unexpected(error::trailing);
  if (count != 0 && op == static_cast<std::uint8_t>(config_op::save))
    return std::unexpected(error::bad_count);
  f.op_ = static_cast<config_op>(op);
  f.count_ = count;
  f.entries_ = in.subspan(config_fixed_size);
  return {};
}

// Builds a config payload in `out`.
class config_writer {
public:
  config_writer(std::span<std::byte> out, config_op op) noexcept : out_(out) {
    if (out_.size() < config_fixed_size) {
      failed_ = error::no_room;
      return;
    }
    out_[0] = static_cast<std::byte>(op);
    out_[1] = std::byte{0};
    size_ = config_fixed_size;
    get_ = op == config_op::get;
    save_ = op == config_op::save;
  }

  // Appends an entry. A get takes keys only (an empty value), a save none.
  status add(std::uint16_t key, std::span<const std::byte> value) noexcept {
    if (failed_)
      return std::unexpected(*failed_);
    if (count_ == max_config_entries || save_)
      return std::unexpected(error::bad_count);
    if (value.size() > max_config_value)
      return std::unexpected(error::too_long);
    if (get_ && !value.empty())
      return std::unexpected(error::bad_value);
    if (out_.size() - size_ < config_entry_header + value.size() ||
        size_ + config_entry_header + value.size() > max_payload)
      return std::unexpected(error::no_room);
    store_le16(out_.data() + size_, key);
    out_[size_ + 2] = static_cast<std::byte>(value.size());
    if (!value.empty())
      std::memmove(out_.data() + size_ + config_entry_header, value.data(), value.size());
    size_ += config_entry_header + value.size();
    out_[1] = static_cast<std::byte>(++count_);
    return {};
  }
  status add_key(std::uint16_t key) noexcept { return add(key, {}); }

  // The payload's size, or the first failure of the constructor.
  size_result finish() const noexcept {
    if (failed_)
      return std::unexpected(*failed_);
    return size_;
  }

private:
  std::span<std::byte> out_;
  std::size_t size_ = 0;
  std::size_t count_ = 0;
  std::optional<error> failed_;
  bool get_ = false;
  bool save_ = false;
};

// ---- the keys this version knows ----

namespace config_key {
inline constexpr std::uint16_t uart_baud = 0x0001;          // u32: 115200, 230400, 460800, 921600
inline constexpr std::uint16_t outputs = 0x0002;            // u32: output:: bits
inline constexpr std::uint16_t cable_delay = 0x0003;        // i64: antenna cable delay, scaled ns
inline constexpr std::uint16_t survey_mode = 0x0004;        // u8: survey_mode
inline constexpr std::uint16_t survey_seconds = 0x0005;     // u32: minimum survey time, s
inline constexpr std::uint16_t survey_accuracy_mm = 0x0006; // u32: survey accuracy limit, mm
inline constexpr std::uint16_t fixed_position = 0x0007;     // 3 x i64: ECEF x, y, z, mm
inline constexpr std::uint16_t pi_clock_hz = 0x0008;        // u32: nominal Pi clock, Hz (0: none)
inline constexpr std::uint16_t last = pi_clock_hz;
} // namespace config_key

namespace output {
inline constexpr std::uint32_t ocxo_10mhz = 1u << 0;
inline constexpr std::uint32_t ensemble_10mhz = 1u << 1;
inline constexpr std::uint32_t pvtrt = 1u << 2;
inline constexpr std::uint32_t pvtrs = 1u << 3;
inline constexpr std::uint32_t pvtrx = 1u << 4;
inline constexpr std::uint32_t all = (1u << 5) - 1;
} // namespace output

enum class survey_mode : std::uint8_t { off = 0, survey_in = 1, fixed = 2 };

// The known keys' values; `present` has bit (key - 1) for each one set.
struct config_values {
  std::uint32_t present = 0;
  std::uint32_t uart_baud = 115200;
  std::uint32_t outputs = 0;
  std::int64_t cable_delay = 0;
  hatproto::survey_mode survey_mode = hatproto::survey_mode::off;
  std::uint32_t survey_seconds = 0;
  std::uint32_t survey_accuracy_mm = 0;
  std::int64_t fixed_position[3] = {0, 0, 0};
  std::uint32_t pi_clock_hz = 0;

  static constexpr std::uint32_t bit(std::uint16_t key) noexcept { return 1u << (key - 1); }
  constexpr bool has(std::uint16_t key) const noexcept { return (present & bit(key)) != 0; }
};

struct config_apply_stats {
  std::size_t applied = 0; // known keys read
  std::size_t unknown = 0; // keys skipped
};

namespace detail {

constexpr bool valid_baud(std::uint32_t b) noexcept {
  return b == 115200 || b == 230400 || b == 460800 || b == 921600;
}

// Reads one known key into `v`; false if the value has the wrong size or range. Unknown
// keys are not passed here.
inline bool read_known(const config_entry& e, config_values& v) noexcept {
  reader r(e.value);
  switch (e.key) {
  case config_key::uart_baud:
    v.uart_baud = r.u32();
    if (!valid_baud(v.uart_baud))
      return false;
    break;
  case config_key::outputs:
    v.outputs = r.u32();
    if ((v.outputs & ~output::all) != 0)
      return false;
    break;
  case config_key::cable_delay:
    v.cable_delay = r.i64();
    break;
  case config_key::survey_mode: {
    const std::uint8_t m = r.u8();
    if (m > 2)
      return false;
    v.survey_mode = static_cast<survey_mode>(m);
    break;
  }
  case config_key::survey_seconds:
    v.survey_seconds = r.u32();
    break;
  case config_key::survey_accuracy_mm:
    v.survey_accuracy_mm = r.u32();
    break;
  case config_key::fixed_position:
    for (auto& c : v.fixed_position)
      c = r.i64();
    break;
  case config_key::pi_clock_hz:
    v.pi_clock_hz = r.u32();
    break;
  default:
    return false;
  }
  if (!r.at_end())
    return false;
  v.present |= config_values::bit(e.key);
  return true;
}

constexpr bool known_key(std::uint16_t k) noexcept { return k >= 1 && k <= config_key::last; }

} // namespace detail

// Reads the known keys of a set or values frame into `v` and skips unknown ones. All or
// nothing: a known key with a value of the wrong size or range (bad_value), or a get or
// save frame (bad_value), leaves `v` unchanged.
inline std::expected<config_apply_stats, error> apply(const config_frame& f,
                                                      config_values& v) noexcept {
  if (f.op() != config_op::set && f.op() != config_op::values)
    return std::unexpected(error::bad_value);
  config_values next = v;
  config_apply_stats stats;
  auto c = f.entries();
  config_entry e;
  while (c.next(e)) {
    if (!detail::known_key(e.key)) {
      ++stats.unknown;
      continue;
    }
    if (!detail::read_known(e, next))
      return std::unexpected(error::bad_value);
    ++stats.applied;
  }
  v = next;
  return stats;
}

// Appends every key present in `v`, in key order.
inline status write(config_writer& w, const config_values& v) noexcept {
  std::byte buf[24];
  for (std::uint16_t k = 1; k <= config_key::last; ++k) {
    if (!v.has(k))
      continue;
    detail::writer b(buf);
    switch (k) {
    case config_key::uart_baud:
      if (!detail::valid_baud(v.uart_baud))
        return std::unexpected(error::bad_value);
      b.u32(v.uart_baud);
      break;
    case config_key::outputs:
      if ((v.outputs & ~output::all) != 0)
        return std::unexpected(error::bad_value);
      b.u32(v.outputs);
      break;
    case config_key::cable_delay:
      b.i64(v.cable_delay);
      break;
    case config_key::survey_mode:
      if (static_cast<std::uint8_t>(v.survey_mode) > 2)
        return std::unexpected(error::bad_value);
      b.u8(static_cast<std::uint8_t>(v.survey_mode));
      break;
    case config_key::survey_seconds:
      b.u32(v.survey_seconds);
      break;
    case config_key::survey_accuracy_mm:
      b.u32(v.survey_accuracy_mm);
      break;
    case config_key::fixed_position:
      for (const auto c : v.fixed_position)
        b.i64(c);
      break;
    case config_key::pi_clock_hz:
      b.u32(v.pi_clock_hz);
      break;
    default:
      break;
    }
    if (auto s = w.add(k, std::span<const std::byte>(buf, b.size())); !s)
      return s;
  }
  return {};
}

} // namespace vtr::hatproto
