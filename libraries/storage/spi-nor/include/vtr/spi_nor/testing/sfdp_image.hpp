// Builds the bytes of an SFDP area from what they are to say, for the model
// (vtr/spi_nor/testing/model.hpp) and for tests of what reads one. The fields' places are
// those vtr/spi_nor/sfdp.hpp names, with its sources. Nothing is checked, so that a test can
// have a table that is wrong.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>

namespace vtr::spi_nor::testing {

// A time in a table: (count + 1) units of its field.
struct sfdp_time {
  std::uint8_t count = 0, unit = 0;
};
// An erase type: 2^exponent bytes (0: none). Units of the time: 1, 16, 128 and 1000 ms.
struct sfdp_erase {
  std::uint8_t exponent = 0, opcode = 0;
  sfdp_time typical{};
  std::uint8_t opcode_four = 0; // in the instruction table; 0: not there
};

// What the basic table says, and the instruction table when there is one.
struct sfdp_facts {
  std::uint8_t minor = 6;
  std::uint8_t dwords = 16;      // of the basic table: 9 has no times, no page size
  std::uint8_t address_code = 0; // 0: three address bytes, 1: three or four, 2: four
  std::uint64_t bytes = 0;       // the array; ignored when density is not 0
  std::uint32_t density = 0;     // the second dword as it is
  std::array<sfdp_erase, 4> erases{};
  std::uint8_t erase_multiplier = 3; // the longest is 2 * (this + 1) times the typical
  std::uint8_t page_exponent = 8;
  sfdp_time page_typical{24, 0}; // units of 8 and 64 us
  std::uint8_t page_multiplier = 2;
  bool busy_in_status = true, busy_in_flags = false;
  std::uint8_t enter_four = 0;    // bits 24 to 31 of the last dword
  bool instruction_table = false; // with the fast read, the page program and the erases' own
};

// An SFDP area and what is in it.
class sfdp_image {
public:
  sfdp_image() noexcept { bytes_.fill(std::byte{0xff}); }
  // The header and the tables that `facts` has.
  explicit sfdp_image(const sfdp_facts& facts) noexcept : sfdp_image() {
    header(1, facts.minor);
    add_table(0xff00, facts.minor, basic(facts), facts.dwords);
    if (facts.instruction_table)
      add_table(0xff84, 0, instructions(facts), 2);
  }

  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return std::span(bytes_).first(size_);
  }
  [[nodiscard]] std::span<std::byte> bytes() noexcept { return std::span(bytes_).first(size_); }

  // The header of an area that has no tables yet.
  void header(std::uint8_t major, std::uint8_t minor) noexcept {
    put(0, 0x50444653); // "SFDP"
    put(4, 0xff000000u | std::uint32_t{major} << 8 | minor);
  }
  // Appends a table of `dwords` dwords (the first of them from `values`) and its header.
  void add_table(std::uint16_t id, std::uint8_t minor, std::span<const std::uint32_t> values,
                 std::uint8_t dwords, std::uint8_t major = 1) noexcept {
    const auto at = static_cast<std::uint32_t>(next_);
    add_header(id, major, minor, dwords, at);
    for (std::uint32_t i = 0; i < dwords && i < values.size(); ++i)
      put(at + 4 * i, values[i]);
    next_ += std::size_t{4} * dwords;
    VTR_ASSERT(next_ <= bytes_.size());
    size_ = next_;
  }
  // Appends a parameter header alone.
  void add_header(std::uint16_t id, std::uint8_t major, std::uint8_t minor, std::uint8_t dwords,
                  std::uint32_t address) noexcept {
    const std::uint32_t at = 8 + 8 * headers_;
    put(at, std::uint32_t{dwords} << 24 | std::uint32_t{major} << 16 | std::uint32_t{minor} << 8 |
                (id & 0xffu));
    put(at + 4, address | std::uint32_t{id} >> 8 << 24);
    bytes_[6] = static_cast<std::byte>(headers_++);
  }
  void put(std::size_t at, std::uint32_t value) noexcept {
    for (std::size_t i = 0; i < 4 && at + i < bytes_.size(); ++i)
      bytes_[at + i] = static_cast<std::byte>(value >> (8 * i));
  }

  static std::array<std::uint32_t, 16> basic(const sfdp_facts& facts) noexcept {
    std::array<std::uint32_t, 16> table{};
    const auto at = [&table](std::size_t n) -> std::uint32_t& { return table[n - 1]; }; // from 1
    at(1) = 0xff000000u | std::uint32_t{facts.address_code} << 17 | 0x2001; // 20h erases 4 KiB
    at(2) = facts.density;
    if (facts.density == 0)
      at(2) = facts.bytes * 8 > std::uint64_t{1} << 31
                  ? 1u << 31 | static_cast<std::uint32_t>(std::bit_width(facts.bytes * 8) - 1)
                  : static_cast<std::uint32_t>(facts.bytes * 8 - 1);
    at(10) = facts.erase_multiplier;
    for (unsigned i = 0; i < facts.erases.size(); ++i) {
      const sfdp_erase& type = facts.erases[i];
      at(8 + i / 2) |= (std::uint32_t{type.exponent} | std::uint32_t{type.opcode} << 8)
                       << (16 * (i % 2));
      at(10) |= (std::uint32_t{type.typical.count} | std::uint32_t{type.typical.unit} << 5)
                << (4 + 7 * i);
    }
    at(11) = facts.page_multiplier | std::uint32_t{facts.page_exponent} << 4 |
             std::uint32_t{facts.page_typical.count} << 8 |
             std::uint32_t{facts.page_typical.unit} << 13;
    at(14) = (facts.busy_in_status ? 4u : 0u) | (facts.busy_in_flags ? 8u : 0u);
    at(16) = std::uint32_t{facts.enter_four} << 24;
    return table;
  }
  static std::array<std::uint32_t, 2> instructions(const sfdp_facts& facts) noexcept {
    std::array<std::uint32_t, 2> table{1u | 1u << 1 | 1u << 6, 0};
    for (unsigned i = 0; i < facts.erases.size(); ++i) {
      if (facts.erases[i].opcode_four != 0)
        table[0] |= 1u << (9 + i);
      table[1] |= std::uint32_t{facts.erases[i].opcode_four} << (8 * i);
    }
    return table;
  }

private:
  static constexpr std::size_t tables_at = 0x80;

  // Room for one table of the largest size beside those of `sfdp_facts`, or many small ones.
  std::array<std::byte, 2048> bytes_{};
  std::size_t size_ = tables_at, next_ = tables_at;
  std::uint32_t headers_ = 0;
};

} // namespace vtr::spi_nor::testing
