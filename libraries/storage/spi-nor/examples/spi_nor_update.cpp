// Puts a new program into a flash chip and looks whether it is really there, on a good chip and
// on some that are not.
#include "bench.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <stdexcept>
#include <vector>
#include <vtr/core/failure.hpp>

namespace spi_nor = vtr::spi_nor;

// guide: put
enum class outcome { good, differs };

// Writes `image` at `offset`, which is a multiple of the erase unit. What stood in the erase
// units it touches is gone, behind the image's end too.
template <vtr::flash::device Flash>
vtr::task<outcome> put(Flash& flash, std::uint64_t offset, std::span<const std::byte> image) {
  const vtr::flash::geometry size = flash.geometry();
  if (image.empty() || size.erase_unit == 0)
    throw std::length_error("an empty image, or a chip that is not open");
  const std::uint64_t units = (image.size() + size.erase_unit - 1) / size.erase_unit;
  const auto erased = co_await flash.erase(offset, units * size.erase_unit);
  erased.value();

  std::vector<std::byte> memory(size.erase_unit); // whole program units, whatever these are
  for (std::size_t at = 0; at < image.size(); at += memory.size()) {
    const auto part = image.subspan(at, std::min(memory.size(), image.size() - at));
    std::ranges::fill(memory, std::byte{0xff});
    std::ranges::copy(part, memory.begin());
    vtr::lease bytes = vtr::lease::borrow(memory);
    bytes.commit(static_cast<std::uint32_t>(memory.size()));
    const auto programmed = co_await flash.program(offset + at, std::move(bytes));
    programmed.status.value();
  }
  // The chip said that all went well. Whether it did is another question.
  for (std::size_t at = 0; at < image.size(); at += memory.size()) {
    const auto part = image.subspan(at, std::min(memory.size(), image.size() - at));
    const auto read = co_await flash.read(offset + at, static_cast<std::uint32_t>(part.size()),
                                          vtr::lease::borrow(memory));
    read.status.value();
    if (!std::ranges::equal(part, read.buffer.bytes()))
      co_return outcome::differs;
  }
  co_return outcome::good;
}
// guide: end

vtr::task<void> update(bench::chip_type& chip, std::span<const std::byte> program) {
  try {
    const auto opened = co_await chip.open();
    opened.value();
    const outcome ended = co_await put(chip, 0x20000, program);
    std::puts(ended == outcome::good ? "written, and read back" : "it does not hold what I wrote");
  } catch (const vtr::failure& e) {
    std::printf("failed: %s\n", e.what());
  }
}

int main() {
  std::vector<std::byte> program(30'000);
  for (std::size_t i = 0; i < program.size(); ++i)
    program[i] = static_cast<std::byte>(i * 7 + (i >> 8));

  bench on;
  bench::chip_type chip(on.loop, on.line, on.buffers);
  const vtr::time::instant before = on.world.now();
  on.run(update(chip, program));
  std::printf("%lld ms for 30,000 bytes\n",
              static_cast<long long>((on.world.now() - before).ns / 1'000'000));

  // guide: faults
  on.part.fail_next(spi_nor::testing::fault::flagged); // the next erase fails, and says so
  on.run(update(chip, program));

  on.part.fail_next(spi_nor::testing::fault::silent); // it fails, and says that all is well
  on.run(update(chip, program));

  on.part.stick(); // it never gets done
  on.run(update(chip, program));
  on.part.unstick();

  on.part.protect(0, 1 << 20, 0x1c); // someone has locked it
  on.run(update(chip, program));
  // guide: end
}
