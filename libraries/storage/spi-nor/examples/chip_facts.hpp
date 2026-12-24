// Asks an SPI flash chip what it is, and shows the beginning of what it holds. It writes nothing.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/spi_nor/device.hpp>

namespace chip_facts {

inline const char* maker(std::uint8_t code) {
  switch (code) {
  case 0x01:
    return "Infineon or Spansion";
  case 0x20:
    return "Micron or ST";
  case 0x9d:
    return "ISSI";
  case 0xc2:
    return "Macronix";
  case 0xc8:
    return "GigaDevice";
  case 0xef:
    return "Winbond";
  default:
    return "a maker that I do not know";
  }
}

// `print` takes what printf takes.
template <class Spi, class Buffers, class Print>
vtr::task<void> show(vtr::spi_nor::device<Spi, Buffers>& chip, Print print) {
  try {
    const auto opened = co_await chip.open();
    opened.value();
    const vtr::flash::geometry size = chip.geometry();
    print("%s, %u KiB, erased by %u bytes%s\n", maker(chip.id().manufacturer),
          static_cast<unsigned>(size.bytes / 1024), static_cast<unsigned>(size.erase_unit),
          chip.read_only() ? ", protected" : "");

    std::array<std::byte, 8> start;
    const auto read = co_await chip.read(0, start.size(), vtr::lease::borrow(start));
    read.status.value();
    print("it begins with");
    for (const std::byte b : start)
      print(" %02x", std::to_integer<unsigned>(b));
    print("\n");
  } catch (const vtr::failure& e) {
    print("no use of this chip: %s\n", e.what());
  }
}

} // namespace chip_facts
