// SDIO's commands, responses and registers as functions without I/O (decision 0219): what
// CMD5, CMD52 and CMD53 carry, the flags of their responses R4 and R5, and the addresses and
// bits of a card's common registers (CCCR) and of each function's (FBR). bus.hpp sends them;
// cis.hpp reads the card's description. Written from the SDIO Simplified Specification,
// version 3.00 (sections and tables cited by number).
#pragma once

#include <cstdint>
#include <vtr/sd/sd.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sdio {

// A card has the functions 1 to 7, each with a space of 17-bit byte addresses (6.1).
// Function 0 is the card's own area: CCCR, FBRs and CIS.
inline constexpr std::uint8_t max_function = 7;
inline constexpr std::uint32_t address_space = 0x2'0000;

// CMD53's nine-bit count (table 5-3): 1 to 511 blocks, or 1 to 512 bytes.
inline constexpr std::uint32_t max_blocks = 511, max_bytes = 512;

namespace cmd {
inline constexpr std::uint8_t io_send_op_cond = 5, io_rw_direct = 52, io_rw_extended = 53;
} // namespace cmd

// How a controller receives the two responses: R4 has neither a CRC nor a command index
// (3.3), as R3; R5 has both (5.2.1), as R1.
inline constexpr sd::response_type r4 = sd::response_type::r3, r5 = sd::response_type::r1;

// --- CMD5 and R4 (3.2, 3.3) -----------------------------------------------------------------

struct operating_conditions {
  bool ready = false;         // C: the card has finished its power-up
  std::uint8_t functions = 0; // besides function 0
  bool memory = false;        // a combo card: SD memory too
  std::uint32_t voltages = 0; // the I/O OCR, bits 23 to 0
};

constexpr operating_conditions parse_r4(std::uint32_t word) noexcept {
  return {.ready = (word >> 31) != 0,
          .functions = static_cast<std::uint8_t>((word >> 28) & 7),
          .memory = ((word >> 27) & 1) != 0,
          .voltages = word & 0xff'ffff};
}

// --- CMD52 and CMD53 (5.1, 5.3) ---------------------------------------------------------------

constexpr std::uint32_t direct_read(std::uint8_t function, std::uint32_t address) noexcept {
  return (std::uint32_t{function} & 7) << 28 | (address & (address_space - 1)) << 9;
}
constexpr std::uint32_t direct_write(std::uint8_t function, std::uint32_t address,
                                     std::uint8_t value) noexcept {
  return 1u << 31 | direct_read(function, address) | value;
}

// Where CMD53's bytes are: all at one address (a FIFO), or at addresses that count up.
enum class addressing : std::uint8_t { fixed, counting };

// CMD53's argument. `count` is 1 to max_blocks blocks, or 1 to max_bytes bytes (512 is sent
// as 0). A count of 0 blocks, a transfer without an end, has no spelling here.
constexpr std::uint32_t extended(bool write, std::uint8_t function, bool blocks, addressing mode,
                                 std::uint32_t address, std::uint32_t count) noexcept {
  return std::uint32_t{write} << 31 | (std::uint32_t{function} & 7) << 28 |
         std::uint32_t{blocks} << 27 | std::uint32_t{mode == addressing::counting} << 26 |
         (address & (address_space - 1)) << 9 | (count & 0x1ff);
}

// R5's flags (table 5-1), where they are in the response's 32 bits.
namespace flag {
inline constexpr std::uint32_t com_crc_error = 1u << 15;   // the command before had a bad CRC
inline constexpr std::uint32_t illegal_command = 1u << 14; // the command before was not legal
inline constexpr std::uint32_t error = 1u << 11;           // this command, or the function's last
inline constexpr std::uint32_t function_number = 1u << 9;
inline constexpr std::uint32_t out_of_range = 1u << 8;
// The ones that fail the command they come with; the other two are about the one before.
inline constexpr std::uint32_t failures = error | function_number | out_of_range;
inline constexpr std::uint32_t about_previous = com_crc_error | illegal_command;
} // namespace flag

constexpr std::uint8_t r5_data(std::uint32_t word) noexcept {
  return static_cast<std::uint8_t>(word & 0xff);
}

// --- the card's common control registers, CCCR (6.9, tables 6-1 and 6-2) ----------------------

namespace cccr {
inline constexpr std::uint32_t revision = 0x00, io_enable = 0x02, io_ready = 0x03,
                               interrupt_enable = 0x04, interrupt_pending = 0x05, io_abort = 0x06,
                               bus_interface = 0x07, capability = 0x08, common_cis = 0x09;
// The range that belongs to the card's maker, and one past its end.
inline constexpr std::uint32_t vendor = 0xf0, vendor_end = 0x100;

inline constexpr std::uint8_t master_interrupt = 1u << 0;         // in interrupt_enable
inline constexpr std::uint8_t card_reset = 1u << 3;               // in io_abort
inline constexpr std::uint8_t width_4 = 2, pull_up_off = 1u << 7; // in bus_interface
inline constexpr std::uint8_t multi_block = 1u << 1, low_speed = 1u << 6,
                              low_speed_4bit = 1u << 7; // in capability
} // namespace cccr

// --- a function's basic registers, FBR (6.10, tables 6-3 and 6-4) ------------------------------

namespace fbr {
constexpr std::uint32_t base(std::uint8_t function) noexcept { return 0x100u * function; }
// Offsets from base().
inline constexpr std::uint32_t interface_code = 0x00, extended_code = 0x01, cis = 0x09,
                               block_size = 0x10;
} // namespace fbr

} // namespace vtr::sdio
