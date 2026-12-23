// Untrusted tables: the input is a part's SFDP area, read as ones past its end. Whatever it
// says, the reader asks for a bounded number of ranges inside the area and ends, and a part
// it calls ready is one that the commands can be computed from.
#include <cstdint>
#include <vector>
#include <vtr/spi_nor/commands.hpp>
#include <vtr/spi_nor/sfdp.hpp>

using namespace vtr::spi_nor;

namespace {
void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

// Erases and programs of the whole array and of its end stay inside it.
void check_part(const part& chip) {
  const std::uint64_t smallest = chip.erases[0].bytes;
  const std::uint64_t offsets[] = {0, chip.bytes - smallest,
                                   smallest * (chip.bytes / smallest / 2)};
  for (const std::uint64_t offset : offsets) {
    const erase_type& type = erase_piece(chip, offset, chip.bytes - offset);
    require(type.bytes != 0 && offset % type.bytes == 0 && offset + type.bytes <= chip.bytes);
    require(erase_command(chip, type, offset).size == 1 + chip.address_bytes());
  }
  const std::uint64_t last = chip.bytes - 1;
  require(program_piece(chip, last, 1, 256) == 1);
  require(program_command(chip, last).size == 1 + chip.address_bytes());
  require(read_command(chip, last).size == 2 + chip.address_bytes());
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  sfdp_reader reader;
  // The header, up to 256 parameter headers, a basic table, the instructions, and a sector
  // map of at most 255 dwords.
  constexpr int most_reads = 1 + 256 + 1 + 1 + 16;
  int reads = 0;
  while (const auto want = reader.next()) {
    require(++reads <= most_reads);
    require(want->bytes != 0 && want->bytes <= sfdp_reader::most_at_once);
    require(want->address + std::uint64_t{want->bytes} <= std::uint64_t{1} << 24);
    std::vector<std::byte> bytes(want->bytes, std::byte{0xff});
    for (std::size_t i = 0; i < bytes.size() && want->address + i < size; ++i)
      bytes[i] = static_cast<std::byte>(data[want->address + i]);
    reader.feed(bytes);
  }
  require(reader.status() != sfdp_status::reading);
  if (reader.status() != sfdp_status::ready)
    return 0;
  part chip = reader.description();
  if (chip.address == addressing::unknown)
    chip.address = addressing::four_mode;
  require(chip.valid());
  check_part(chip);
  return 0;
}
