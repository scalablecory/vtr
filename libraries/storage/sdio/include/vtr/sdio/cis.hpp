// Reads a card information structure (CIS), the chain of tuples in which an SDIO card
// describes itself and each of its functions (SDIO Simplified Specification 3.00, 6.11 and
// chapter 16), without I/O: the reader says which byte it wants next and is given it.
//
//   cis_reader reader(pointer, cis_kind::common);
//   while (auto address = reader.next())
//     reader.take(<the byte at *address of function 0>);
//   reader.state(); // and what it found, in reader.found()
//
// The chain is the card's word, so it is not trusted: it must lie in the CIS area (table
// 6-5), and it ends at the latest after `max_tuples` tuples, which bounds the bytes asked
// for. Bodies of tuples the reader does not know are skipped, not read.
#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace vtr::sdio {

inline constexpr std::uint32_t cis_begin = 0x1000, cis_end = 0x1'8000; // table 6-5
inline constexpr unsigned max_tuples = 64;

// Whose chain it is: the card's own, or one of its functions'.
enum class cis_kind : std::uint8_t { common, function };

// How far a reader is, or how its chain ended.
enum class cis_state : std::uint8_t {
  reading,
  complete,   // the chain ended and had what is mandatory for its kind
  empty,      // the chain had no tuple: how a card marks a function that is not there (6.12)
  incomplete, // it ended without a mandatory tuple (table 16-2), or with one cut short
  runaway,    // it left the CIS area, or had more than max_tuples tuples
};

// What the reader keeps. A field no tuple gave is 0.
struct cis_info {
  std::uint16_t manufacturer = 0, product = 0; // CISTPL_MANFID (16.6)
  // CISTPL_FUNCE: the largest block, and the most bytes in a CMD53 without blocks.
  std::uint16_t max_block_size = 0;
  std::uint32_t max_clock_hz = 0; // common only: the rate of one data line (table 16-7)
  std::uint16_t ready_ticks = 0;  // function only: time to become ready, 10 ms each
};

// The clock that a TRAN_SPEED byte stands for (table 16-7); 0 for a reserved value.
constexpr std::uint32_t transfer_rate(std::uint8_t code) noexcept {
  constexpr std::array<std::uint32_t, 4> units{10'000, 100'000, 1'000'000, 10'000'000};
  constexpr std::array<std::uint8_t, 16> tenths{0,  10, 12, 13, 15, 20, 25, 30,
                                                35, 40, 45, 50, 55, 60, 70, 80};
  if ((code & 7) >= units.size() || (code & 0x80) != 0)
    return 0;
  return units[code & 7] * tenths[(code >> 3) & 0xf];
}

// See the header comment.
class cis_reader {
public:
  constexpr cis_reader(std::uint32_t pointer, cis_kind kind) noexcept : at_(pointer), kind_(kind) {
    check_place();
  }

  // The address, in function 0, of the byte that take() is to be given; nothing when the
  // reader is done.
  [[nodiscard]] constexpr std::optional<std::uint32_t> next() const noexcept {
    if (state_ != cis_state::reading)
      return std::nullopt;
    return at_;
  }

  constexpr void take(std::uint8_t value) noexcept {
    if (state_ != cis_state::reading)
      return;
    ++at_;
    switch (part_) {
    case part::code:
      code_ = value;
      if (value == code_end)
        return finish();
      if (++tuples_ > max_tuples) {
        state_ = cis_state::runaway;
        return;
      }
      if (value != code_null) // a null tuple is its code alone (16.2)
        part_ = part::link;
      break;
    case part::link:
      last_ = value == link_end;
      link_ = value;
      body_at_ = 0;
      wanted_ = wanted();
      body_.fill(0);
      if (wanted_ == 0)
        return end_tuple();
      part_ = part::body;
      break;
    case part::body:
      body_[body_at_++] = value;
      if (body_at_ == wanted_)
        return end_tuple();
      break;
    }
    check_place();
  }

  [[nodiscard]] constexpr cis_state state() const noexcept { return state_; }
  [[nodiscard]] constexpr const cis_info& found() const noexcept { return found_; }

private:
  enum class part : std::uint8_t { code, link, body };
  static constexpr std::uint8_t code_null = 0x00, code_manufacturer = 0x20, code_function_id = 0x21,
                                code_extension = 0x22, code_end = 0xff, link_end = 0xff;
  // How much of a CISTPL_FUNCE's body matters: up to the ready time (table 16-8).
  static constexpr std::uint8_t extension_bytes = 0x1e;

  // The bytes to read of the tuple's body: none of one that is not known here.
  [[nodiscard]] constexpr std::uint8_t wanted() const noexcept {
    std::uint8_t most = 0;
    if (code_ == code_manufacturer)
      most = 4;
    else if (code_ == code_extension)
      most = extension_bytes;
    return link_ < most ? link_ : most;
  }

  [[nodiscard]] constexpr std::uint16_t half(std::uint8_t at) const noexcept {
    return static_cast<std::uint16_t>(body_[at] | body_[at + 1u] << 8);
  }

  // The tuple's body has been read as far as it matters: keeps it, and goes to the next one.
  constexpr void end_tuple() noexcept {
    if (code_ == code_manufacturer && link_ >= 4) {
      found_.manufacturer = half(0);
      found_.product = half(2);
      has_manufacturer_ = true;
    } else if (code_ == code_function_id) {
      has_function_id_ = true;
    } else if (code_ == code_extension && link_ != 0) {
      take_extension();
    }
    at_ += static_cast<std::uint32_t>(link_ - wanted_);
    part_ = part::code;
    if (last_)
      return finish();
    check_place();
  }

  // The first extension of the chain's own kind counts (16.7.3, 16.7.4: there is one).
  constexpr void take_extension() noexcept {
    if (kind_ == cis_kind::common && body_[0] == 0 && link_ >= 4 && !has_extension_) {
      found_.max_block_size = half(1);
      found_.max_clock_hz = transfer_rate(body_[3]);
      has_extension_ = found_.max_block_size != 0 && found_.max_clock_hz != 0;
    } else if (kind_ == cis_kind::function && body_[0] == 1 && link_ >= 0x0e && !has_extension_) {
      found_.max_block_size = half(0x0c);
      // Cards before SDIO 1.10 end before the ready time.
      found_.ready_ticks = link_ >= extension_bytes ? half(0x1c) : std::uint16_t{0};
      has_extension_ = found_.max_block_size != 0; // 0 is not valid (table 16-9)
    }
  }

  constexpr void finish() noexcept {
    if (tuples_ == 0)
      state_ = cis_state::empty;
    else if (kind_ == cis_kind::common ? has_manufacturer_ : has_function_id_ && has_extension_)
      state_ = cis_state::complete;
    else
      state_ = cis_state::incomplete;
  }

  constexpr void check_place() noexcept {
    if (at_ < cis_begin || at_ >= cis_end)
      state_ = cis_state::runaway;
  }

  std::uint32_t at_; // the byte wanted next
  cis_kind kind_;
  cis_state state_ = cis_state::reading;
  part part_ = part::code;
  unsigned tuples_ = 0; // seen so far, the end tuple not counted
  // The tuple being read: its code and link, whether it is the chain's last, and its body.
  std::uint8_t code_ = 0, link_ = 0, wanted_ = 0, body_at_ = 0;
  bool last_ = false;
  bool has_manufacturer_ = false, has_function_id_ = false, has_extension_ = false;
  std::array<std::uint8_t, extension_bytes> body_{};
  cis_info found_;
};

} // namespace vtr::sdio
