// Reads a part's description out of its SFDP area (JEDEC JESD216, Serial Flash
// Discoverable Parameters), with no I/O: the reader says which bytes it wants next and is
// given them.
//
//   sfdp_reader reader;
//   while (auto want = reader.next())
//     reader.feed(the `want->bytes` bytes at `want->address` of the SFDP area);
//   if (reader.status() == sfdp_status::ready)
//     use(reader.description());
//
// JESD216 itself was not read. The fields' places and meanings are those that Linux's
// `drivers/mtd/spi-nor/sfdp.c` and `sfdp.h` give them (read as a reference for behaviour),
// checked against the tables of QEMU's `hw/block/m25p80_sfdp.c`.
//
// It reads the header, each parameter header, and then:
// - the Basic Flash Parameter Table (ID FF00h) with the newest minor revision, the longest
//   of those: its first 16 dwords at most, and the times and the page size only where it
//   has 11 of them (9 is a table of the first revision);
// - the 4-byte address instruction table (FF84h), when there is one;
// - the sector map (FF81h), when there is one: an erase type counts only if every region of
//   every map has it, since a driver over this erases with one size everywhere.
// Other tables are passed over. The bytes are the part's and are not trusted: whatever they
// are, the reader asks for a bounded number of bytes, at most 64 at a time, all of them
// inside the 24-bit SFDP area, and ends.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/spi_nor/part.hpp>

namespace vtr::spi_nor {

// How far the reader is, and how it ended.
enum class sfdp_status : std::uint8_t {
  reading,
  ready,
  no_table,    // no "SFDP" signature
  malformed,   // a table that contradicts itself or runs out of the area
  unsupported, // a table this reader has no use for: an unknown major revision, no basic
               // table, an array over 4 GiB, no erase size that covers the array
};

// Bytes of the SFDP area.
struct sfdp_range {
  std::uint32_t address = 0, bytes = 0;
};

// See the header comment.
class sfdp_reader {
public:
  static constexpr std::uint32_t most_at_once = 64;

  // What to read next; nullopt once the reader has ended.
  [[nodiscard]] std::optional<sfdp_range> next() const noexcept;
  // The bytes next() asked for: exactly that many.
  void feed(std::span<const std::byte> bytes) noexcept;

  [[nodiscard]] sfdp_status status() const noexcept { return status_; }
  // What the table says, once status() is ready. `address` may still be unknown.
  [[nodiscard]] const part& description() const noexcept { return part_; }

private:
  enum class stage : std::uint8_t { header, parameter_headers, basic, instructions, sector_map };
  struct table {
    std::uint32_t address = 0;
    std::uint8_t minor = 0, dwords = 0; // dwords 0: none found
  };

  void end(sfdp_status s) noexcept { status_ = s; }
  void feed_header(std::span<const std::byte> bytes) noexcept;
  void feed_parameter_header(std::span<const std::byte> bytes) noexcept;
  void feed_basic(std::span<const std::byte> bytes) noexcept;
  void feed_instructions(std::span<const std::byte> bytes) noexcept;
  void feed_sector_map(std::span<const std::byte> bytes) noexcept;
  void sector_map_dword(std::uint32_t dword) noexcept;
  // Starts the next table the part has after `done`, or finishes.
  void after(stage done) noexcept;
  void finish() noexcept;
  void choose_addressing() noexcept;

  sfdp_status status_ = sfdp_status::reading;
  stage stage_ = stage::header;
  std::uint32_t headers_ = 0, header_ = 0; // how many, and the next to read
  table basic_, instructions_, map_;
  part part_;                      // erase types in the table's order until finish()
  std::uint32_t enter_four_ = 0;   // the basic table's bits for 4-byte addressing
  std::uint32_t address_code_ = 0; // its first dword's address bytes field
  bool four_instructions_ = false; // the instruction table has reads and programs
  // The sector map's walk: dwords read, dwords left of the descriptor under way, whether
  // that is a map (or a command), whether it is the last, its regions' sum, and the erase
  // types that every region so far has (bit i: type i).
  std::uint32_t map_read_ = 0, left_ = 0;
  bool in_map_ = false, last_map_ = false, map_done_ = false;
  std::uint64_t regions_ = 0;
  std::uint8_t everywhere_ = 0xf;
};

} // namespace vtr::spi_nor

#include <vtr/spi_nor/detail/sfdp_impl.hpp> // IWYU pragma: export
