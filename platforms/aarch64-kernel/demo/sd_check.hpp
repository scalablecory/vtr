// The SD demo's checks (sd_demo.cpp, the rpi_3b_sd image), shared with its simulated twin
// (platforms/rpi-3b/sim_sd.cpp) so that both run the same code: identify the card, read
// blocks across it one, eight and 128 at a time and check each against the pattern
// qemu_run.py's --sd-pattern writes (block i starts with i as a little-endian word, then
// ((i * 131) ^ (j * 7) ^ (j >> 8)) & 0xff), write two blocks near the end and read them back.
// A card whose block 0 is something else is not written: its first blocks are read twice.
// `print` is printf-like (the platform's serial print on the image).
#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>

namespace vtr::sd_demo {

using print_fn = void (*)(const char* fmt, ...) noexcept;

// The byte at offset j of block `lba` in the pattern.
constexpr std::byte pattern_byte(std::uint32_t lba, std::uint32_t j) noexcept {
  if (j < 4)
    return static_cast<std::byte>((lba >> (8 * j)) & 0xff);
  return static_cast<std::byte>(((lba * 131) ^ (j * 7) ^ (j >> 8)) & 0xff);
}

inline bool is_pattern(std::span<const std::byte> b, std::uint32_t lba) noexcept {
  for (std::uint32_t j = 0; j < 512; ++j)
    if (b[j] != pattern_byte(lba, j))
      return false;
  return true;
}

// Reads [first, first + count) in requests of `per` blocks and checks every block.
template <class Card>
task<bool> read_check(Card& c, buffer_pool& pool, print_fn print, std::uint64_t first,
                      std::uint32_t count, std::uint32_t per) {
  for (std::uint32_t done = 0; done < count; done += per) {
    // A failed read throws (decision 0096; libraries/storage/sd's README, Errors): taken here as
    // its code.
    io::completion<std::size_t> r{std::unexpected(io::error::closed), {}};
    try {
      r = co_await c.read_blocks(first + done, per, pool.try_acquire());
    } catch (const vtr::failure& e) {
      r.status = std::unexpected(e.code());
    }
    if (!r.status) {
      print("sd: read of %u blocks at %llu failed (%d)\n", per,
            static_cast<unsigned long long>(first + done), static_cast<int>(r.status.error()));
      co_return false;
    }
    for (std::uint32_t i = 0; i < per; ++i)
      if (!is_pattern(r.buffer.bytes().subspan(std::size_t{i} * 512, 512),
                      static_cast<std::uint32_t>(first + done + i))) {
        print("sd: block %llu does not hold its pattern\n",
              static_cast<unsigned long long>(first + done + i));
        co_return false;
      }
  }
  co_return true;
}

// Whether block 0 holds the pattern; true for a read that fails, which read_check reports.
template <class Card>
task<bool> patterned(Card& c, buffer_pool& pool) {
  try {
    const auto r = co_await c.read_blocks(0, 1, pool.try_acquire());
    co_return !r.status || is_pattern(r.buffer.bytes(), 0);
  } catch (const vtr::failure&) {
    co_return true;
  }
}

// A card without the pattern (one a board booted from) is only read: `count` blocks from
// `first`, 128 a request and then eight, have to be the same both times.
template <class Card>
task<bool> read_twice(Card& c, buffer_pool& pool, print_fn print, std::uint64_t first,
                      std::uint32_t count) {
  std::uint64_t lba = first;
  try {
    for (std::uint32_t done = 0; done < count; done += 128) {
      lba = first + done;
      const auto whole = co_await c.read_blocks(lba, 128, pool.try_acquire());
      bool same = whole.status.has_value();
      for (std::uint32_t part = 0; same && part < 128; part += 8) {
        lba = first + done + part;
        const auto again = co_await c.read_blocks(lba, 8, pool.try_acquire());
        same = again.status && std::memcmp(whole.buffer.bytes().data() + std::size_t{part} * 512,
                                           again.buffer.bytes().data(), std::size_t{8} * 512) == 0;
      }
      if (!same) {
        print("sd: blocks at %llu are not the same twice\n", static_cast<unsigned long long>(lba));
        co_return false;
      }
    }
  } catch (const vtr::failure& e) {
    print("sd: read of blocks at %llu failed (%d)\n", static_cast<unsigned long long>(lba),
          static_cast<int>(e.code()));
    co_return false;
  }
  co_return true;
}

// What run() found: 0 all checked, 1 a check failed, 2 no card.
enum class outcome : int { ok = 0, failed = 1, no_card = 2 };

// The demo, from init() to the counters. `pool`: leases of at least 64 KiB (128 blocks).
template <class Card, class Host>
task<outcome> run(Card& card, const Host& hc, buffer_pool& pool, print_fn print,
                  time::clock_ref clock) {
  const time::instant start = clock.now();
  if (auto r = co_await card.init({}); !r) {
    print("sd: no card (%d)\n", static_cast<int>(r.error()));
    co_return outcome::no_card;
  }
  const auto& i = card.info();
  const auto id = sd::parse_cid(i.cid);
  char name[9] = {}; // the OEM's two characters, a space, the product's five
  name[0] = id.oem[0];
  name[1] = id.oem[1];
  name[2] = ' ';
  std::memcpy(name + 3, id.product, 5);
  for (char& ch : name)
    if (ch != 0 && (ch < 0x20 || ch > 0x7e))
      ch = '?';
  print("sd: %s card %s, %llu blocks, RCA %x, %u-bit bus at %u Hz, identified in %u ms\n",
        i.high_capacity ? "SDHC/SDXC" : (i.version2 ? "SDSC v2" : "SDSC v1"), name,
        static_cast<unsigned long long>(i.blocks), static_cast<unsigned>(i.rca),
        static_cast<unsigned>(i.bus_width), static_cast<unsigned>(i.clock_hz),
        static_cast<unsigned>((clock.now() - start).ns / 1'000'000));
  const std::uint64_t last = i.blocks - 1;
  const bool own = co_await patterned(card, pool); // a card made for this demo
  bool ok = true;
  if (own) {
    ok = co_await read_check(card, pool, print, 0, 16, 1);
    ok = ok && co_await read_check(card, pool, print, 64, 64, 8);
    ok = ok && co_await read_check(card, pool, print, 1024, 256, 128);
    ok = ok && co_await read_check(card, pool, print, last, 1, 1);
    if (ok)
      print("sd: blocks read and checked: 337 (single, 8 and 128 per request)\n");
  } else {
    ok = co_await read_twice(card, pool, print, 0, 1024);
    if (ok)
      print("sd: no test pattern: 1024 blocks read twice, the same; nothing written\n");
  }
  // A write and its read-back: two blocks near the end, written with their own pattern.
  if (own && ok) {
    lease w = pool.try_acquire();
    for (std::uint32_t b = 0; b < 2; ++b) {
      std::byte* p = w.append(512).data();
      const auto lba = static_cast<std::uint32_t>(last - 2 + b);
      for (std::uint32_t j = 0; j < 512; ++j)
        p[j] = pattern_byte(lba, j);
    }
    io::outcome<std::size_t> written = std::unexpected(io::error::closed);
    try {
      const auto wr = co_await card.write_blocks(last - 2, std::move(w));
      written = wr.status;
    } catch (const vtr::failure& e) {
      written = std::unexpected(e.code());
    }
    if (!written)
      print("sd: write of 2 blocks failed (%d)\n", static_cast<int>(written.error()));
    ok = written.has_value();
    if (ok)
      ok = co_await read_check(card, pool, print, last - 2, 2, 2);
    print("sd: write and read-back of 2 blocks %s\n", ok ? "ok" : "FAILED");
  }
  const auto& cs = card.stats();
  const auto& hs = hc.stats();
  print("sd: %llu reads, %llu writes, %llu blocks; %llu commands, %llu data blocks, %llu "
        "errors\n",
        static_cast<unsigned long long>(cs.reads), static_cast<unsigned long long>(cs.writes),
        static_cast<unsigned long long>(cs.blocks_read + cs.blocks_written),
        static_cast<unsigned long long>(hs.commands),
        static_cast<unsigned long long>(hs.data_blocks),
        static_cast<unsigned long long>(hs.command_errors + hs.data_errors + hs.command_timeouts +
                                        hs.data_timeouts));
  co_return ok ? outcome::ok : outcome::failed;
}

} // namespace vtr::sd_demo
