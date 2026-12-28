// A card or a disk with an exFAT volume on it, for a program that keeps files there. What each
// call does is in <vtr/drive/drive.hpp>; for FAT it is the same.
//
//   vtr::exfat::drive drive(card, {.ours = "/night-recorder.csv"});
//   co_await drive.append("/night-recorder.csv", "7:00,4\n");
//   co_await drive.keep("/recorder-settings.txt", "20 degrees\n");
//
// `card` is any io::block_device: sd::card, usb::stick, nvme::drive, uring::block_file.
//
// A power cut that tears a directory sector can hide the file that was being changed, not only on
// exFAT's own volumes but from this drive too: until a repair, load() of it throws `corrupt`. The
// next append(), keep() or open() repairs a volume that is this program's, and the file is back.
// Bytes that are not its own may then stand after the last ones that were safe; last_repair()
// counts such files (repair_report::notes).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/drive/drive.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/partition/identify.hpp>

namespace vtr::exfat {

// exFAT as vtr::drive::basic_drive wants a file system to be; fat/drive.hpp has FAT's. The
// volume's own calls, which both file systems have, are used as they are.
struct drive_system {
  static constexpr std::size_t cache_sectors = 8;
  template <class D>
  using volume = exfat::volume<D, cache_sectors>;
  using error = exfat::error;
  using file = exfat::file;
  using entry_info = exfat::entry_info;
  using repair_report = exfat::repair_report;
  using format_options = exfat::format_options;

  // mount()'s answer when no such volume begins there, and identify()'s when one seems to.
  static constexpr error no_volume = error::not_exfat;
  static constexpr partition::contents on_disk = partition::contents::exfat;

  // The memory of a mount: the sectors, then the volume's table of letters that are alike.
  static constexpr std::size_t memory(std::uint32_t block_size) noexcept {
    return cache_sectors * block_size + upcase_room * sizeof(std::uint32_t);
  }
  // Whether a volume begins with this block. Its name is enough: a volume whose first boot region
  // is damaged mounts from the second, and one that does not mount is still not free space.
  static bool begins_volume(std::span<const std::byte> block, std::uint32_t /*block_size*/,
                            std::uint64_t /*blocks*/) noexcept {
    return detail::names_exfat(block);
  }
  // Where a volume keeps a copy of its first block (3.1).
  static constexpr std::uint32_t first_block_copy = 12;
  template <class V, class D>
  static task<result<void>> mount(V& volume, D& device, std::span<std::byte> memory,
                                  bool read_only) {
    const parts of = split(device, memory);
    return volume.mount(device, of.sectors, of.letters, {.read_only = read_only});
  }
  template <class V, class D>
  static task<result<void>> mount_from_copies(V& volume, D& device, std::span<std::byte> memory) {
    const parts of = split(device, memory);
    return volume.mount_from_copies(device, of.sectors, of.letters);
  }
  // The number that the volume got when it was made.
  static constexpr std::uint32_t number_of(const layout& volume) noexcept { return volume.serial; }
  static constexpr std::size_t repair_words(const layout& volume) noexcept {
    return repair_bitmap_words(volume);
  }
  template <class V>
  static task<result<check_report>> repair(V& volume, std::span<std::uint64_t> bitmap,
                                           repair_report& changed, std::uint32_t /*most_proven*/) {
    return exfat::repair(volume, bitmap, &changed);
  }
  // For a person who has asked for it: also the first block, of a volume that is not mounted.
  template <class V, class D>
  static task<result<check_report>>
  repair_from_copies(V& volume, D& device, std::span<std::byte> memory,
                     std::span<std::uint64_t> bitmap, repair_report& changed) {
    const parts of = split(device, memory);
    return exfat::repair_from_copies(volume, device, of.sectors, of.letters, bitmap, &changed);
  }
  template <class D>
  static task<result<layout>> format(D& device, std::span<std::byte> memory, format_options how) {
    return exfat::format(device, memory, how);
  }
  // Whether somebody has marked the file as one that stays as it is.
  static constexpr bool is_protected(const file& one) noexcept {
    return (one.attributes & attr::read_only) != 0;
  }
  // When a file was last written, year - 1980 << 25 and so on (drive/clock.hpp).
  static constexpr std::uint32_t time_of(const entry_info& entry) noexcept {
    return entry.modify_time;
  }

private:
  // The memory of a mount in its two parts (memory()).
  struct parts {
    std::span<std::byte> sectors;
    std::span<std::uint32_t> letters;
  };
  template <class D>
  static parts split(D& device, std::span<std::byte> memory) noexcept {
    const std::size_t sectors = cache_sectors * device.geometry().block_size;
    auto* const letters = new (memory.data() + sectors) std::uint32_t[upcase_room];
    return {memory.first(sectors), {letters, upcase_room}};
  }
};

// basic_drive with an exFAT volume, and the date that exFAT gives a file.
template <io::block_device D, class Clock = vtr::drive::no_clock>
class drive : public vtr::drive::basic_drive<D, drive_system, Clock> {
public:
  using vtr::drive::basic_drive<D, drive_system, Clock>::basic_drive;

  // For a drive without a clock: the date that files get from now on, until the next call of this
  // (exfat.hpp's set_time). Without one they are of 1980. False, and nothing changes, for a time
  // that exFAT cannot write.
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
drive(D&, C&) -> drive<D, C>;
template <class D, vtr::drive::clock C>
drive(D&, C&, vtr::drive::options) -> drive<D, C>;

} // namespace vtr::exfat
