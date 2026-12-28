// A card or a disk with a FAT volume on it, for a program that keeps files there. What each call
// does is in <vtr/drive/drive.hpp>; for exFAT it is the same.
//
//   vtr::fat::drive drive(card, {.ours = "/cellar-weather.csv"});
//   co_await drive.append("/cellar-weather.csv", "7:00,4\n");
//   co_await drive.keep("/cellar-settings.txt", "20 degrees\n");
//
// `card` is any io::block_device: sd::card, usb::stick, nvme::drive, uring::block_file.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/drive/drive.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/partition/identify.hpp>

namespace vtr::fat {

// FAT as vtr::drive::basic_drive wants a file system to be. The volume's own calls, which both
// file systems have, are used as they are.
template <class Letters = all_letters>
struct drive_system {
  static constexpr std::size_t cache_sectors = 8;
  template <class D>
  using volume = fat::volume<D, cache_sectors, Letters>;
  using error = fat::error;
  using file = fat::file;
  using entry_info = fat::entry_info;
  using repair_report = fat::repair_report;
  using format_options = fat::format_options;

  // mount()'s answer when no such volume begins there, and identify()'s when one seems to.
  static constexpr error no_volume = error::not_fat;
  static constexpr partition::contents on_disk = partition::contents::fat;

  // The memory of a mount.
  static constexpr std::size_t memory(std::uint32_t block_size) noexcept {
    return cache_sectors * block_size;
  }
  // Whether a volume begins with this block, in so many blocks.
  static bool begins_volume(std::span<const std::byte> block, std::uint32_t block_size,
                            std::uint64_t blocks) noexcept {
    return parse_boot_sector(block, block_size, blocks).has_value();
  }
  // Where a volume keeps a copy of its first block: FAT32 does, and FAT12 and FAT16 have other
  // things there, which begin no volume.
  static constexpr std::uint32_t first_block_copy = detail::backup_boot_sector;
  template <class V, class D>
  static task<result<void>> mount(V& volume, D& device, std::span<std::byte> memory, bool read_only,
                                  bool from_copies) {
    return volume.mount(device, memory, {.read_only = read_only, .from_copies = from_copies});
  }
  // The number that the volume got when it was made.
  static constexpr std::uint32_t number_of(const layout& volume) noexcept {
    return volume.volume_id;
  }
  static constexpr std::size_t repair_words(const layout& volume) noexcept {
    return repair_bitmap_words(volume);
  }
  template <class V>
  static task<result<check_report>> repair(V& volume, std::span<std::uint64_t> bitmap,
                                           repair_report& changed, bool /*restores*/,
                                           std::uint32_t most_proven) {
    return fat::repair(volume, bitmap, &changed, most_proven);
  }
  // Whether repair() writes a first block from its copy when it is told to (`restores`). Not for
  // FAT32: its volumes are what a disk had before something else more often than any other's.
  static constexpr bool restores_first_block = false;
  // For a person who has asked for it: also the first block.
  template <class V>
  static task<result<check_report>> repair_from_copies(V& volume, std::span<std::uint64_t> bitmap,
                                                       repair_report& changed) {
    return fat::repair(volume, bitmap, {.from_copies = true}, &changed);
  }
  template <class D>
  static task<result<layout>> format(D& device, std::span<std::byte> memory, format_options how) {
    return fat::format(device, memory, how);
  }
  // Whether somebody has marked the file as one that stays as it is.
  static constexpr bool is_protected(const file& one) noexcept {
    return (one.attributes & attr::read_only) != 0;
  }
  // When a file was last written, year - 1980 << 25 and so on (drive/clock.hpp).
  static constexpr std::uint32_t time_of(const entry_info& entry) noexcept {
    return std::uint32_t{entry.write_date} << 16 | entry.write_time;
  }
};

// basic_drive with a FAT volume, and the date that FAT gives a file.
//
// `Letters`: which names are one name (name.hpp). As on other systems, they are alike in capitals
// and small letters of any alphabet; `drive<D, ascii_letters>` knows only A to Z, and is smaller.
template <io::block_device D, class Letters = all_letters, class Clock = vtr::drive::no_clock>
class drive : public vtr::drive::basic_drive<D, drive_system<Letters>, Clock> {
public:
  using vtr::drive::basic_drive<D, drive_system<Letters>, Clock>::basic_drive;

  // For a drive without a clock: the date that files get from now on, until the next call of this
  // (fat.hpp's set_time). Without one they are of 1980. False, and nothing changes, for a time that
  // FAT cannot write.
  bool set_time(const calendar_time& now) noexcept
    requires std::same_as<Clock, vtr::drive::no_clock>
  {
    return this->volume_.set_time(now);
  }
};
template <class D>
drive(D&) -> drive<D>;
template <class D>
drive(D&, vtr::drive::options) -> drive<D>;
template <class D, vtr::drive::clock C>
drive(D&, C&) -> drive<D, all_letters, C>;
template <class D, vtr::drive::clock C>
drive(D&, C&, vtr::drive::options) -> drive<D, all_letters, C>;

} // namespace vtr::fat
