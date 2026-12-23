// What the USB demos do with a stick (usb::msc::legacy::disk), the same over either controller. It
// is also what to run against a real stick, so **it writes only to one that its owner marked**:
// its first 64 KiB are `stick_mark` and then zeros, all of it read without an error. Any other,
// an empty one too, is identified and read, no more, and the log says how to mark it. Emptiness
// says nothing: ext4, LVM, btrfs and some RAID labels leave the first block zero. Nor does the
// text alone: fdisk keeps the start of the first block, and mdadm and ZFS its first 4 KiB and
// more, so a stick that was put to use after it was marked has something after the text.
//
// A marked one gets a pattern in its middle and a text in its last block, then in its first
// 32 MiB a FAT and an exFAT file system, each formatted, used, checked and mounted again; at the
// end it is marked again. A run that breaks off in between leaves it unmarked.
//
// With VTR_STORAGE_PULL the stick is read without end instead, until it is pulled out.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/block/slice.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/mass_storage_legacy.hpp>

namespace demo {

using ull = unsigned long long;

// Where the file systems go, and the memory of the checks. All of it is lent to the device in
// whole cache lines.
inline constexpr std::uint64_t volume_bytes = std::uint64_t{32} << 20;
inline constexpr std::size_t cache_sectors = 8;
alignas(64) inline std::byte stick_buffer[65536];
alignas(64) inline std::byte stick_cache[cache_sectors * vtr::usb::scsi::max_block_size];
inline std::uint32_t stick_upcase[vtr::exfat::upcase_room];
inline std::uint64_t stick_bitmap[2 * (volume_bytes / 512 / 64)];

inline vtr::lease stick_lease() { return vtr::lease::borrow(stick_buffer); }

template <class Disk>
vtr::task<bool> write_filled(Disk& disk, std::uint64_t lba, std::uint32_t count,
                             std::uint8_t seed) {
  vtr::lease data = stick_lease();
  const auto bytes = data.append(count * disk.geometry().block_size);
  for (std::size_t i = 0; i < bytes.size(); ++i)
    bytes[i] = static_cast<std::byte>(seed == 0 ? 0 : i * 7 + (i >> 9) * 13 + seed);
  const auto c = co_await disk.write_blocks(lba, std::move(data));
  co_return c.status.has_value();
}
template <class Disk>
vtr::task<bool> reads_filled(Disk& disk, std::uint64_t lba, std::uint32_t count,
                             std::uint8_t seed) {
  std::memset(stick_buffer, 0xee, sizeof stick_buffer);
  const auto c = co_await disk.read_blocks(lba, count, stick_lease());
  if (!c.status)
    co_return false;
  const auto bytes = c.buffer.bytes();
  for (std::size_t i = 0; i < bytes.size(); ++i)
    if (bytes[i] != static_cast<std::byte>(seed == 0 ? 0 : i * 7 + (i >> 9) * 13 + seed))
      co_return false;
  co_return true;
}

inline constexpr std::string_view last_block_text = "vtr: the last block";

// Named also in the check sheet of plan/phase-13k-hardware-ready.md and in this platform's
// CMakeLists.txt (stick_mark): change all three.
inline constexpr std::string_view stick_mark = "vtr: overwrite this stick";

// The mark and the zeros after it: all of stick_buffer.
template <class Disk>
vtr::task<bool> is_marked(Disk& disk) {
  const std::uint32_t count = sizeof stick_buffer / disk.geometry().block_size;
  std::memset(stick_buffer, 0xee, sizeof stick_buffer);
  const auto c = co_await disk.read_blocks(0, count, stick_lease());
  if (!c.status || *c.status != sizeof stick_buffer || c.buffer.size() != sizeof stick_buffer)
    co_return false;
  const auto bytes = c.buffer.bytes();
  if (std::memcmp(bytes.data(), stick_mark.data(), stick_mark.size()) != 0)
    co_return false;
  for (const std::byte b : bytes.subspan(stick_mark.size()))
    if (b != std::byte{0})
      co_return false;
  co_return true;
}

template <class Disk>
vtr::task<bool> mark_again(const char* who, Disk& disk) {
  vtr::lease data = stick_lease();
  const auto bytes = data.append(sizeof stick_buffer);
  std::memset(bytes.data(), 0, bytes.size());
  std::memcpy(bytes.data(), stick_mark.data(), stick_mark.size());
  const auto c = co_await disk.write_blocks(0, std::move(data));
  bool ok = c.status.has_value();
  if (ok) {
    const auto flushed = co_await disk.flush();
    ok = flushed.has_value();
  }
  if (ok)
    ok = co_await is_marked(disk);
  vtr::platform::print("%s: the stick is %s\n", who, ok ? "marked again" : "NOT MARKED AGAIN");
  co_return ok;
}

template <class Disk>
vtr::task<bool> check_blocks(const char* who, Disk& disk) {
  const auto g = disk.geometry();
  const std::uint64_t middle = g.block_count / 2;
  bool ok = co_await write_filled(disk, middle, g.max_transfer_blocks, 5);
  if (ok)
    ok = co_await reads_filled(disk, middle, g.max_transfer_blocks, 5);
  if (ok) {
    vtr::lease data = stick_lease();
    std::memset(data.append(g.block_size).data(), 0, g.block_size);
    std::memcpy(stick_buffer, last_block_text.data(), last_block_text.size());
    const auto c = co_await disk.write_blocks(g.block_count - 1, std::move(data), {},
                                              vtr::io::block_write::fua);
    ok = c.status.has_value();
  }
  if (ok) {
    std::memset(stick_buffer, 0, g.block_size);
    const auto c = co_await disk.read_blocks(g.block_count - 1, 1, stick_lease());
    ok = c.status &&
         std::memcmp(c.buffer.bytes().data(), last_block_text.data(), last_block_text.size()) == 0;
  }
  vtr::platform::print("%s: 64 KiB at block %llu and the last block, %llu: %s\n", who,
                       static_cast<ull>(middle), static_cast<ull>(g.block_count - 1),
                       ok ? "written and read back" : "WRONG");
  co_return ok;
}

// What requests cost here: the longest read, then the same blocks one at a time.
template <class Disk>
vtr::task<bool> time_reads(const char* who, vtr::exec::executor& ex, Disk& disk) {
  const std::uint32_t count = disk.geometry().max_transfer_blocks;
  const auto begin = ex.now();
  auto c = co_await disk.read_blocks(0, count, stick_lease());
  const auto middle = ex.now();
  for (std::uint32_t i = 0; c.status && i < count; ++i)
    c = co_await disk.read_blocks(i, 1, stick_lease());
  const auto end = ex.now();
  if (!c.status)
    co_return false;
  vtr::platform::print("%s: 64 KiB read in %lld us by one request, in %lld us by %u\n", who,
                       static_cast<long long>((middle - begin).ns / 1000),
                       static_cast<long long>((end - middle).ns / 1000), count);
  co_return true;
}

// A mounted volume of either kind: a file with a long name in a directory, written and synced.
template <class Volume>
vtr::task<bool> put_file(Volume& v, std::string_view text) {
  if (!co_await v.mkdir("/Notes"))
    co_return false;
  auto f = co_await v.open("/Notes/written on a stick.txt", {.create = true});
  if (!f)
    co_return false;
  vtr::lease data = stick_lease();
  std::memcpy(data.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  const auto written = co_await v.write(*f, 0, std::move(data));
  if (!written.first)
    co_return false;
  const auto closed = co_await v.unmount();
  co_return closed.has_value();
}
template <class Volume>
vtr::task<bool> has_file(Volume& v, std::string_view text) {
  auto f = co_await v.open("/notes/WRITTEN on a stick.txt", {.write = false});
  if (!f)
    co_return false;
  std::memset(stick_buffer, 0, sizeof stick_buffer);
  const auto r = co_await v.read(*f, 0, stick_lease());
  co_return r.first && *r.first == text.size() &&
      std::memcmp(r.second.bytes().data(), text.data(), text.size()) == 0;
}

inline bool say_volume(const char* who, const char* kind, bool ok) {
  vtr::platform::print("%s: %s on the stick: %s\n", who, kind,
                       ok ? "a file written, mounted again and read, the check clean" : "FAILED");
  return ok;
}

template <class Disk>
vtr::task<bool> check_fat(const char* who, vtr::block::slice<Disk>& part) {
  static vtr::fat::volume<vtr::block::slice<Disk>, cache_sectors> v;
  constexpr std::string_view text = "A file on FAT.\n";
  const auto made = co_await vtr::fat::format(part, stick_buffer);
  if (!made)
    co_return say_volume(who, "FAT", false);
  auto up = co_await v.mount(part, stick_cache);
  bool ok = up.has_value();
  if (ok)
    ok = co_await put_file(v, text);
  if (ok) {
    up = co_await v.mount(part, stick_cache);
    ok = up.has_value();
  }
  if (ok)
    ok = co_await has_file(v, text);
  if (ok) {
    const auto report = co_await vtr::fat::check(v, stick_bitmap);
    ok = report && report->clean() && report->files == 1;
  }
  const auto down = co_await v.unmount();
  co_return say_volume(who, "FAT", ok && down.has_value());
}

template <class Disk>
vtr::task<bool> check_exfat(const char* who, vtr::block::slice<Disk>& part) {
  static vtr::exfat::volume<vtr::block::slice<Disk>, cache_sectors> v;
  constexpr std::string_view text = "A file on exFAT.\n";
  const auto made = co_await vtr::exfat::format(part, stick_buffer);
  if (!made)
    co_return say_volume(who, "exFAT", false);
  auto up = co_await v.mount(part, stick_cache, stick_upcase);
  bool ok = up.has_value();
  if (ok)
    ok = co_await put_file(v, text);
  if (ok) {
    up = co_await v.mount(part, stick_cache, stick_upcase);
    ok = up.has_value();
  }
  if (ok)
    ok = co_await has_file(v, text);
  if (ok) {
    const auto report = co_await vtr::exfat::check(v, stick_bitmap);
    ok = report && report->clean() && report->files == 1;
  }
  const auto down = co_await v.unmount();
  co_return say_volume(who, "exFAT", ok && down.has_value());
}

// Whether a write to a protected medium is refused as state_conflict (read_only).
template <class Disk>
vtr::task<bool> write_is_refused(const char* who, Disk& disk) {
  vtr::io::testing::caught seen;
  try {
    (void)co_await write_filled(disk, 0, 1, 1);
  } catch (const vtr::failure& failed) {
    seen = {vtr::io::testing::kind_of(failed), failed.code()};
  }
  const bool refused = seen == vtr::io::testing::caught{vtr::io::testing::thrown::state_conflict,
                                                        vtr::errc::read_only};
  vtr::platform::print("%s: a write to the protected medium is %s\n", who,
                       refused ? "refused" : "NOT REFUSED");
  co_return refused;
}

template <class Disk>
vtr::task<bool> check_medium(const char* who, vtr::exec::executor& ex, Disk& disk) {
  const auto g = disk.geometry();
  if (g.block_count < 1024) {
    vtr::platform::print("%s: a stick of fewer than 1024 blocks is not checked\n", who);
    co_return false;
  }
  auto& blocks = disk.converted(); // a failure throws; FAT and exFAT get the old form
  // Before anything is written, and a failure throws past every write.
  const bool marked = co_await is_marked(blocks);
  // The last block can be read. What it holds does not matter.
  (void)co_await reads_filled(blocks, g.block_count - 1, 1, 0);
  if (!co_await time_reads(who, ex, blocks))
    co_return false;
  if (!marked) {
    vtr::platform::print("%s: the stick does not carry the mark: it was only read\n", who);
    vtr::platform::print("%s: to have ALL OF IT OVERWRITTEN, mark it on Linux: "
                         "printf '%s' | sudo dd of=/dev/sdX bs=64K conv=sync,fsync\n",
                         who, stick_mark.data());
    co_return true;
  }
  if (g.read_only)
    co_return co_await write_is_refused(who, blocks);
  bool sound = co_await check_blocks(who, blocks);
  const std::uint64_t whole = volume_bytes / g.block_size;
  vtr::block::slice<Disk> part(disk, 0, g.block_count / 4 < whole ? g.block_count / 4 : whole);
  if (sound)
    sound = co_await check_fat(who, part);
  if (sound)
    sound = co_await check_exfat(who, part);
  const bool again = co_await mark_again(who, blocks);
  co_return sound && again;
}

// Reads until the stick is gone: the read ends with io_failure (not_connected).
template <class Disk>
vtr::task<bool> read_until_pulled(const char* who, Disk& disk) {
  vtr::platform::print("%s: reading the stick; pull it out\n", who);
  vtr::io::testing::caught seen;
  std::uint64_t reads = 0;
  try {
    for (;; ++reads)
      (void)co_await disk.read_blocks(0, disk.geometry().max_transfer_blocks, stick_lease());
  } catch (const vtr::failure& failed) {
    seen = {vtr::io::testing::kind_of(failed), failed.code()};
  }
  const bool gone = seen == vtr::io::testing::caught{vtr::io::testing::thrown::io_failure,
                                                     vtr::errc::not_connected};
  vtr::platform::print("%s: the stick is gone during a read (%s) after %s reads\n", who,
                       gone ? "io_failure, not_connected" : "ANOTHER FAILURE",
                       reads != 0 ? "some" : "no");
  co_return gone;
}

// Starts `disk` on the enumerated device `d` and checks it. An empty reader is given 20 s to
// get a medium.
template <class Host, class Disk>
vtr::task<bool> check_stick(const char* who, Host& hc, vtr::exec::executor& ex, Disk& disk,
                            vtr::usb::device& d, vtr::lease scratch) {
  using namespace vtr;
  const auto config = co_await usb::read_configuration(hc, ex, d, 0, scratch, {});
  const auto f = usb::msc::find_storage(scratch.bytes());
  if (!config || !f) {
    platform::print("%s: no bulk-only SCSI interface\n", who);
    co_return false;
  }
  auto up = co_await disk.start(d, *f, {});
  if (!up && disk.attached() && up.error() == io::error::not_connected) {
    platform::print("%s: the stick has no medium; put one in\n", who);
    const auto end = ex.now() + time::seconds(20);
    while (!up && ex.now() < end) {
      co_await ex.sleep_for(time::milliseconds(200));
      up = co_await disk.find_medium({});
    }
  }
  if (!up) {
    platform::print("%s: the stick did not start (%d)\n", who, static_cast<int>(up.error()));
    co_return false;
  }
  const auto& info = disk.info();
  platform::print("%s: stick '%s' '%s', unit 0 of %u, %llu blocks of %u bytes, %s\n", who,
                  info.id.vendor.data(), info.id.product.data(), info.units,
                  static_cast<ull>(info.capacity.blocks), info.capacity.block_size,
                  info.write_protected ? "write-protected" : "writable");
  bool ok = false;
  try {
#ifdef VTR_STORAGE_PULL
    ok = co_await read_until_pulled(who, disk.converted());
#else
    ok = co_await check_medium(who, ex, disk);
#endif
  } catch (const failure& failed) {
    platform::print("%s: the stick failed: %s (%s)\n", who,
                    io::testing::name_of(io::testing::kind_of(failed)), failed.what());
  }
  const auto& seen = disk.stats();
  platform::print("%s: %llu commands, %llu blocks read, %llu written, %llu recoveries\n", who,
                  static_cast<ull>(seen.commands), static_cast<ull>(seen.blocks_read),
                  static_cast<ull>(seen.blocks_written), static_cast<ull>(seen.recoveries));
  co_return ok;
}

} // namespace demo
