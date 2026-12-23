// The flash demo's checks (spi_nor_demo.cpp), shared with its simulated twin
// (sim/sim_spi_nor.cpp) so that both run the same code: open the part, and in two sectors, one
// of them past what three address bytes reach, find old data, erase, program over the ends of
// three pages and read back, with the bytes around left as they were. What it leaves in the
// flash is what tools/test-runner/nor_flash.py (qemu_run.py's --flash-check) expects of the
// image's file: change both.
// `print` is printf-like (the platform's serial print on the image).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::flash_demo {

using print_fn = void (*)(const char* fmt, ...) noexcept;

inline constexpr std::byte old_data{0x5a}, erased{0xff};
inline constexpr std::uint32_t sector_bytes = 4096;
inline constexpr std::array<std::uint32_t, 2> sectors{0x10000, 0x1235000};
inline constexpr std::uint32_t data_at = 0x80, data_bytes = 600;

// Byte i of what is programmed into the sector at `sector`.
constexpr std::byte data_byte(std::uint32_t sector, std::uint32_t i) noexcept {
  return static_cast<std::byte>((i * 7 + (sector >> 12)) & 0xff);
}

// Reads the sector with the last bytes before it and the first after it, and compares each
// with what it is to hold: old data everywhere, or outside the sector and in it 0xff but for
// the data.
template <class Flash>
task<bool> sector_holds(Flash& part, buffer_pool& pool, std::uint32_t sector, bool changed) {
  constexpr std::uint32_t around = 16, piece = 512;
  for (std::uint32_t at = sector - around; at < sector + sector_bytes + around;) {
    const std::uint32_t take = std::min(piece, sector + sector_bytes + around - at);
    const auto got = co_await part.read(at, take, pool.try_acquire());
    if (!got.status || got.buffer.size() != take)
      co_return false;
    for (std::uint32_t i = 0; i < take; ++i) {
      const std::uint32_t in_sector = at + i - sector; // wraps before it
      std::byte want = old_data;
      if (changed && in_sector < sector_bytes)
        want = in_sector - data_at < data_bytes ? data_byte(sector, in_sector - data_at) : erased;
      if (got.buffer.bytes()[i] != want)
        co_return false;
    }
    at += take;
  }
  co_return true;
}

template <class Flash>
task<bool> change_sector(Flash& part, buffer_pool& pool, print_fn print, std::uint32_t sector) {
  const bool was_old = co_await sector_holds(part, pool, sector, false);
  const auto wiped = co_await part.erase(sector, sector_bytes);
  lease data = pool.try_acquire();
  if (!was_old || !wiped || !data) {
    print("flash: 0x%x did not hold old data, or was not erased\n", static_cast<unsigned>(sector));
    co_return false;
  }
  const std::span<std::byte> room = data.append(data_bytes);
  for (std::uint32_t i = 0; i < data_bytes; ++i)
    room[i] = data_byte(sector, i);
  auto wrote = co_await part.program(sector + data_at, std::move(data));
  wrote.buffer = {}; // the pool may have one buffer
  const bool holds = co_await sector_holds(part, pool, sector, true);
  const bool good = wrote.status.has_value() && holds;
  print("flash: 0x%x erased, programmed and read back: %s\n", static_cast<unsigned>(sector),
        good ? "ok" : "WRONG");
  co_return good;
}

// `part` is an spi_nor::device not yet opened; the pool's buffers hold data_bytes.
template <class Flash>
task<void> run(Flash& part, buffer_pool& pool, print_fn print, bool& ok) {
  try {
    const auto opened = co_await part.open();
    print("flash: part %02x %02x %02x, %u KiB, erased by %u\n", part.id().manufacturer,
          part.id().type[0], part.id().type[1], static_cast<unsigned>(part.geometry().bytes / 1024),
          static_cast<unsigned>(part.geometry().erase_unit));
    bool good = opened.has_value() && part.geometry().erase_unit == sector_bytes;
    for (const std::uint32_t sector : sectors) {
      const bool changed = co_await change_sector(part, pool, print, sector);
      good = good && changed;
    }
    ok = good;
  } catch (const vtr::failure& failed) {
    print("flash: %s\n", failed.what());
  }
  print("flash demo %s\n", ok ? "ok" : "FAILED");
}

} // namespace vtr::flash_demo
