// The commands of a serial NOR flash part with no I/O: which bytes a command is, how a
// range splits into pages and erases, and what the part's status bytes mean. All of it is
// computed from a `part` (vtr/spi_nor/part.hpp).
//
// Opcodes and the status register's bits: Winbond W25Q128JV, revision I, chapters 7 and 8.
// Those with four address bytes, the error bits in the status register and the flag status
// register: Linux's `drivers/mtd/spi-nor/` (core.c, spansion.c, micron-st.c), read as a
// reference for behaviour.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/spi_nor/part.hpp>

namespace vtr::spi_nor {

namespace opcode {
inline constexpr std::uint8_t page_program = 0x02, page_program_four = 0x12;
inline constexpr std::uint8_t write_disable = 0x04, read_status = 0x05, write_enable = 0x06;
inline constexpr std::uint8_t fast_read = 0x0b, fast_read_four = 0x0c;
inline constexpr std::uint8_t clear_status_30h = 0x30, clear_status_82h = 0x82;
inline constexpr std::uint8_t clear_flag_status = 0x50, read_flag_status = 0x70;
inline constexpr std::uint8_t read_sfdp = 0x5a, read_id = 0x9f;
inline constexpr std::uint8_t release_power_down = 0xab;
inline constexpr std::uint8_t enter_four_mode = 0xb7, leave_four_mode = 0xe9;
} // namespace opcode

// The status register's bits (05h). `erase_failed` and `program_failed` mean that only
// where the part has failure_flags::status_30h or status_82h.
namespace status_bit {
inline constexpr std::uint8_t busy = 0x01, write_enabled = 0x02;
inline constexpr std::uint8_t erase_failed = 0x20, program_failed = 0x40;
} // namespace status_bit

// The flag status register's bits (70h).
namespace flag_bit {
inline constexpr std::uint8_t ready = 0x80, erase_failed = 0x20, program_failed = 0x10;
inline constexpr std::uint8_t protected_range = 0x02;
} // namespace flag_bit

// The bytes that start a command: its opcode, address and dummy byte.
struct command {
  std::array<std::byte, 6> bytes{};
  std::uint8_t size = 0;

  [[nodiscard]] constexpr std::span<const std::byte> span() const noexcept {
    return std::span(bytes).first(size);
  }
  constexpr void append(std::uint32_t byte) noexcept {
    bytes[size++] = static_cast<std::byte>(byte & 0xff);
  }
};

// An opcode with an address of `address_bytes` bytes, the highest first.
constexpr command addressed(std::uint8_t opcode, std::uint64_t offset,
                            std::uint32_t address_bytes) noexcept {
  command out;
  out.append(opcode);
  for (std::uint32_t left = address_bytes; left-- > 0;)
    out.append(static_cast<std::uint32_t>(offset >> (8 * left)));
  return out;
}

// Reads the SFDP area at `address`: always three address bytes, then a dummy byte.
constexpr command sfdp_command(std::uint32_t address) noexcept {
  command out = addressed(opcode::read_sfdp, address, 3);
  out.append(0);
  return out;
}
// The fast read: the array's bytes from `offset` on follow the dummy byte.
constexpr command read_command(const part& chip, std::uint64_t offset) noexcept {
  const bool own = chip.address == addressing::four_opcodes;
  command out =
      addressed(own ? opcode::fast_read_four : opcode::fast_read, offset, chip.address_bytes());
  out.append(0);
  return out;
}
// Programs the bytes that follow it, which must stay in the page of `offset`.
constexpr command program_command(const part& chip, std::uint64_t offset) noexcept {
  const bool own = chip.address == addressing::four_opcodes;
  return addressed(own ? opcode::page_program_four : opcode::page_program, offset,
                   chip.address_bytes());
}
constexpr command erase_command(const part& chip, const erase_type& type,
                                std::uint64_t offset) noexcept {
  const bool own = chip.address == addressing::four_opcodes;
  return addressed(own ? type.opcode_four : type.opcode, offset, chip.address_bytes());
}

// How many of `bytes` bytes at `offset` one program command takes: up to the end of the
// page, and at most `most`, which is a power of two.
constexpr std::uint32_t program_piece(const part& chip, std::uint64_t offset, std::uint64_t bytes,
                                      std::uint32_t most) noexcept {
  const std::uint32_t window = chip.page < most ? chip.page : most;
  const std::uint64_t room = window - offset % window;
  return static_cast<std::uint32_t>(bytes < room ? bytes : room);
}

// The largest erase type that starts at `offset` and fits in `bytes`. Both are multiples
// of the smallest type, so there is one.
constexpr const erase_type& erase_piece(const part& chip, std::uint64_t offset,
                                        std::uint64_t bytes) noexcept {
  const erase_type* best = &chip.erases[0];
  for (const erase_type& type : chip.erases)
    if (type.bytes != 0 && type.bytes <= bytes && offset % type.bytes == 0)
      best = &type;
  return *best;
}

// Whether a status byte says that the part is ready for a command: the flag status
// register's where the part has one, else the status register's. All ones is what a bus
// with no part on it reads, and never ready.
constexpr bool is_ready(const part& chip, std::uint8_t status) noexcept {
  if (status == 0xff)
    return false;
  return chip.failures == failure_flags::flag_status ? (status & flag_bit::ready) != 0
                                                     : (status & status_bit::busy) == 0;
}

// What the part says of a program or an erase once it is ready.
enum class outcome : std::uint8_t { done, failed, refused };

// `status` is the byte is_ready() accepted, `before` the status register just before the
// command. In the status register the bits count only if they were not set before: parts
// without error bits have protection settings there.
constexpr outcome outcome_of(const part& chip, std::uint8_t before, std::uint8_t status) noexcept {
  switch (chip.failures) {
  case failure_flags::none:
    return outcome::done;
  case failure_flags::status_30h:
  case failure_flags::status_82h: {
    const int risen = status & ~before & (status_bit::erase_failed | status_bit::program_failed);
    return risen != 0 ? outcome::failed : outcome::done;
  }
  case failure_flags::flag_status:
    if ((status & flag_bit::protected_range) != 0)
      return outcome::refused;
    return (status & (flag_bit::erase_failed | flag_bit::program_failed)) != 0 ? outcome::failed
                                                                               : outcome::done;
  }
  return outcome::failed;
}

// The opcode that clears the part's failure flags; nullopt when it has none.
constexpr std::optional<std::uint8_t> clear_opcode(failure_flags flags) noexcept {
  switch (flags) {
  case failure_flags::none:
    return std::nullopt;
  case failure_flags::status_30h:
    return opcode::clear_status_30h;
  case failure_flags::status_82h:
    return opcode::clear_status_82h;
  case failure_flags::flag_status:
    return opcode::clear_flag_status;
  }
  return std::nullopt;
}

// Which failure flags a part of this manufacturer has where its SFDP table names none.
constexpr failure_flags flags_of(const jedec_id& id) noexcept {
  switch (id.manufacturer) {
  case 0x01: // Spansion
    return failure_flags::status_30h;
  case 0x34: // Infineon, Cypress
    return failure_flags::status_82h;
  default:
    return failure_flags::none;
  }
}

// Whether `bits`, the status register's protection bits that are set, protect any of this
// part's array. Any of them does, but for bit 5 alone on the Winbond W25Q128JV, where it says
// at which end the range of bits 2 to 4 begins (its data sheet, revision I). Other parts, and
// larger ones of the same maker, may have a fourth protection bit there.
constexpr bool protects(const jedec_id& id, std::uint8_t bits) noexcept {
  constexpr std::uint8_t which_end = 0x20;
  const bool w25q128jv = id == jedec_id{0xef, {0x40, 0x18}} || id == jedec_id{0xef, {0x70, 0x18}};
  return bits != 0 && !(w25q128jv && bits == which_end);
}

} // namespace vtr::spi_nor
