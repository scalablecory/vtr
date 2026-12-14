// Reading unwind tables: the failure codes, a view of a table section at its address in
// the image, the memory policies stack loads go through, and a bounded reader for the
// DWARF encodings (fixed-size integers, LEB128, and the DW_EH_PE pointer encodings of the
// Linux Standard Base Core Specification 5.0, section 10.5).
//
// Tables are input the image carries, so every read is bounded by its section: a length,
// a LEB128 or an encoded pointer that runs past the end is `truncated`, never a read
// beyond it. Nothing here allocates or throws (the unwinder runs inside a throw).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace vtr::unwind {

// Why the unwinder could not go on. Each is a value (decision 0096 item 4: the unwinder
// is the runtime a throw runs in; it never throws).
enum class error : std::uint8_t {
  truncated,   // a record, LEB128 or pointer runs past its section
  malformed,   // a field holds a value the format forbids (a CIE id where an FDE is due)
  unsupported, // a valid encoding, opcode or augmentation this unwinder does not take
  limit,       // a bound was reached: rule stack, expression stack or steps, frames
  no_entry,    // no FDE covers the program counter
  memory,      // a stack load the memory policy refused
  bad_register // a rule names a register the architecture's descriptor does not track
};

// A table section as the image holds it: its bytes, and the address they have in the
// image's address space (the base of pc-relative pointers). In an image the bytes are
// at that address; a test or fuzz target places them at any address it likes.
template <class Word>
struct section {
  std::span<const std::byte> bytes;
  Word address = 0;

  // The byte offset of `at` in the section, or nullopt when `at` is outside it.
  [[nodiscard]] constexpr std::optional<std::size_t> offset_of(Word at) const noexcept {
    if (at < address || at - address >= bytes.size()) {
      return std::nullopt;
    }
    return static_cast<std::size_t>(at - address);
  }
};

// Loads from the stack and through indirect pointers. `direct_memory` reads the address
// as it is (the image's own stack and tables); `bounded_memory` serves loads only inside
// one window and refuses the rest (tests, the fuzz target, a walk of another image).
template <class Word>
struct direct_memory {
  // Reads `size` bytes (1, 2, 4 or 8) at `at`, zero-extended. Never fails.
  [[nodiscard]] std::optional<std::uint64_t> load(Word at, std::size_t size) const noexcept {
    std::uint64_t value = 0;
    // NOLINTNEXTLINE(performance-no-int-to-ptr): the address is the image's own memory.
    std::memcpy(&value, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(at)), size);
    return value;
  }
};

// Serves loads inside `window` only; a load that leaves it, even in part, is refused.
template <class Word>
struct bounded_memory {
  section<Word> window;

  [[nodiscard]] constexpr std::optional<std::uint64_t> load(Word at,
                                                            std::size_t size) const noexcept {
    const auto offset = window.offset_of(at);
    if (!offset || window.bytes.size() - *offset < size) {
      return std::nullopt;
    }
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < size; ++i) {
      value |= static_cast<std::uint64_t>(window.bytes[*offset + i]) << (8 * i);
    }
    return value;
  }
};

// The DW_EH_PE pointer encodings: the low nibble is the format, bits 4 to 6 what the
// value is relative to, bit 7 an indirection.
namespace pe {
inline constexpr std::uint8_t absptr = 0x00;
inline constexpr std::uint8_t uleb128 = 0x01;
inline constexpr std::uint8_t udata2 = 0x02;
inline constexpr std::uint8_t udata4 = 0x03;
inline constexpr std::uint8_t udata8 = 0x04;
inline constexpr std::uint8_t sleb128 = 0x09;
inline constexpr std::uint8_t sdata2 = 0x0a;
inline constexpr std::uint8_t sdata4 = 0x0b;
inline constexpr std::uint8_t sdata8 = 0x0c;
inline constexpr std::uint8_t pcrel = 0x10;
inline constexpr std::uint8_t datarel = 0x30;
inline constexpr std::uint8_t indirect = 0x80;
inline constexpr std::uint8_t omit = 0xff;
} // namespace pe

// A cursor over one section. Each read checks the bounds; the first failure sticks
// (`failed()`), later reads return zero, so a parser checks once per record.
template <class Word>
class reader {
public:
  constexpr reader(section<Word> sec, std::size_t offset, std::size_t end) noexcept
      : sec_(sec), at_(offset), end_(end <= sec.bytes.size() ? end : sec.bytes.size()) {
    if (offset > end_) {
      fail(error::truncated);
    }
  }

  [[nodiscard]] constexpr std::size_t offset() const noexcept { return at_; }
  [[nodiscard]] constexpr std::size_t end() const noexcept { return end_; }
  [[nodiscard]] constexpr bool at_end() const noexcept { return at_ >= end_; }
  [[nodiscard]] constexpr Word address() const noexcept {
    return static_cast<Word>(sec_.address + at_);
  }
  [[nodiscard]] constexpr bool failed() const noexcept { return failure_.has_value(); }
  [[nodiscard]] constexpr error failure() const noexcept { return *failure_; }
  constexpr void fail(error why) noexcept {
    if (!failure_) {
      failure_ = why;
    }
    at_ = end_;
  }

  // Little-endian unsigned integer of `size` bytes (1 to 8).
  constexpr std::uint64_t fixed(std::size_t size) noexcept {
    if (end_ - at_ < size) {
      fail(error::truncated);
      return 0;
    }
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < size; ++i) {
      value |= static_cast<std::uint64_t>(sec_.bytes[at_ + i]) << (8 * i);
    }
    at_ += size;
    return value;
  }
  constexpr std::uint8_t u8() noexcept { return static_cast<std::uint8_t>(fixed(1)); }

  // Unsigned LEB128. More than ten bytes, or bits past 64, is `malformed`.
  constexpr std::uint64_t uleb() noexcept {
    std::uint64_t value = 0;
    for (unsigned shift = 0;; shift += 7) {
      if (at_ >= end_) {
        fail(error::truncated);
        return 0;
      }
      const auto byte = static_cast<std::uint8_t>(sec_.bytes[at_++]);
      if (shift == 63 && (byte & 0x7eU) != 0) {
        fail(error::malformed);
        return 0;
      }
      value |= static_cast<std::uint64_t>(byte & 0x7fU) << shift;
      if ((byte & 0x80U) == 0) {
        return value;
      }
      if (shift == 63) {
        fail(error::malformed);
        return 0;
      }
    }
  }

  // Signed LEB128, the same bounds.
  constexpr std::int64_t sleb() noexcept {
    std::uint64_t value = 0;
    for (unsigned shift = 0;; shift += 7) {
      if (at_ >= end_) {
        fail(error::truncated);
        return 0;
      }
      const auto byte = static_cast<std::uint8_t>(sec_.bytes[at_++]);
      if (shift == 63 && byte != 0 && byte != 0x7f) {
        fail(error::malformed);
        return 0;
      }
      value |= static_cast<std::uint64_t>(byte & 0x7fU) << shift;
      if ((byte & 0x80U) == 0) {
        if (shift < 57 && (byte & 0x40U) != 0) {
          value |= ~std::uint64_t{0} << (shift + 7);
        }
        return static_cast<std::int64_t>(value);
      }
    }
  }

  // Skips `count` bytes.
  constexpr void skip(std::uint64_t count) noexcept {
    if (count > end_ - at_) {
      fail(error::truncated);
      return;
    }
    at_ += static_cast<std::size_t>(count);
  }

  // A NUL-terminated string of at most `max` bytes, copied into `out`; returns its
  // length. Longer is `unsupported` (no augmentation the unwinder takes is that long).
  template <std::size_t N>
  constexpr std::size_t string(std::array<char, N>& out) noexcept {
    for (std::size_t i = 0;; ++i) {
      const auto c = static_cast<char>(u8());
      if (failed()) {
        return 0;
      }
      if (c == '\0') {
        return i;
      }
      if (i + 1 >= N) {
        fail(error::unsupported);
        return 0;
      }
      out[i] = c;
    }
  }

  // An encoded pointer. `datarel_base` is the base of datarel values (the
  // .eh_frame_hdr start; nullopt where datarel is not defined). An indirect pointer is
  // loaded through `memory`. `pe::omit` is the caller's to handle; here it is malformed.
  template <class Memory>
  constexpr Word pointer(std::uint8_t encoding, const Memory& memory,
                         std::optional<Word> datarel_base = std::nullopt) noexcept {
    if (encoding == pe::omit) {
      fail(error::malformed);
      return 0;
    }
    const Word place = address();
    std::uint64_t raw = 0;
    switch (encoding & 0x0fU) {
    case pe::absptr:
      raw = fixed(sizeof(Word));
      break;
    case pe::uleb128:
      raw = uleb();
      break;
    case pe::udata2:
      raw = fixed(2);
      break;
    case pe::udata4:
      raw = fixed(4);
      break;
    case pe::udata8:
      raw = fixed(8);
      break;
    case pe::sleb128:
      raw = static_cast<std::uint64_t>(sleb());
      break;
    case pe::sdata2:
      raw = static_cast<std::uint64_t>(static_cast<std::int16_t>(fixed(2)));
      break;
    case pe::sdata4:
      raw = static_cast<std::uint64_t>(static_cast<std::int32_t>(fixed(4)));
      break;
    case pe::sdata8:
      raw = fixed(8);
      break;
    default:
      fail(error::unsupported);
      return 0;
    }
    auto value = static_cast<Word>(raw);
    switch (encoding & 0x70U) {
    case 0:
      break;
    case pe::pcrel:
      value = static_cast<Word>(value + place);
      break;
    case pe::datarel:
      if (!datarel_base) {
        fail(error::unsupported);
        return 0;
      }
      value = static_cast<Word>(value + *datarel_base);
      break;
    default:
      fail(error::unsupported);
      return 0; // textrel, funcrel, aligned
    }
    if (failed()) {
      return 0;
    }
    if ((encoding & pe::indirect) != 0) {
      const auto loaded = memory.load(value, sizeof(Word));
      if (!loaded) {
        fail(error::memory);
        return 0;
      }
      value = static_cast<Word>(*loaded);
    }
    return value;
  }

private:
  section<Word> sec_;
  std::size_t at_;
  std::size_t end_;
  std::optional<error> failure_;
};

// The size in bytes of a fixed-size encoding's value, or 0 for a variable one (LEB128)
// or one this unwinder does not take.
template <class Word>
constexpr std::size_t encoded_size(std::uint8_t encoding) noexcept {
  switch (encoding & 0x0fU) {
  case pe::absptr:
    return sizeof(Word);
  case pe::udata2:
  case pe::sdata2:
    return 2;
  case pe::udata4:
  case pe::sdata4:
    return 4;
  case pe::udata8:
  case pe::sdata8:
    return 8;
  default:
    return 0;
  }
}

} // namespace vtr::unwind
