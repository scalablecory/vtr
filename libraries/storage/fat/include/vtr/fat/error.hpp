// What an operation of a FAT volume, its checker or format() fails with, and a text for each.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/core/failure.hpp>

namespace vtr::fat {

// Why an operation failed. After io, try again; after writes_lost, never.
enum class error : std::uint8_t {
  io = 1,      // the device failed a request; the volume still has what it was to write. When a
               // sector is lost for good: volume::mount_from_copies() reads the files around it
  not_fat,     // no FAT boot sector, or a BPB with values out of range
  unsupported, // a sector size other than the device's block size, ...
  corrupt,     // a structure that cannot be right (a chain loop, a cluster out of range)
  not_found,
  exists,
  not_dir,
  is_dir,
  not_empty,
  no_space, // no free cluster or directory entry
  invalid_name,
  too_large,        // a file past 4 GiB - 1
  read_only,        // also after an unmount() that failed at its last step
  invalid_argument, // a bad path or offset, a lease with no room, a handle of an earlier mount,
                    // any call on a volume that is not mounted
  needs_repair,     // found dirty at mount: writes wait for repair() (check.hpp)
  writes_lost,      // a flush failed after file data had left the cache: what was written since
                    // the last sync() that succeeded may be lost, and nothing more is written
                    // until a new mount (volume::abandon(); decision 0241)
  reads_copy,       // sector 0 or one of the FAT cannot be read, and nothing shows that its
                    // second copy is as new: a file whose place only that copy says is not given,
                    // and nothing is written. volume::mount_from_copies() reads by the copy;
                    // repair() (check.hpp) mends the FAT where it can prove it, and never sector 0
};

// What happened, for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::io: // `drive` gives this text too: its call is open_from_copies()
    return "the disk failed to read or write: see that it is still connected, and try again; if it "
           "goes on, a part of it is lost: the call that ends in from_copies() reads the rest";
  case error::not_fat:
    return "no FAT volume was found here: the disk may be empty, or hold another file system";
  case error::unsupported:
    return "this kind of FAT volume, or something on it, is not supported";
  case error::corrupt:
    return "the volume is damaged: a repair may help";
  case error::not_found:
    return "there is no file or directory of that name";
  case error::exists:
    return "there is a file or directory of that name already";
  case error::not_dir:
    return "a part of the path is a file, not a directory";
  case error::is_dir:
    return "that is a directory, not a file";
  case error::not_empty:
    return "the directory is not empty";
  case error::no_space:
    return "the volume is full, or its first directory takes no more names";
  case error::invalid_name:
    return "that name cannot be used on a FAT volume";
  case error::too_large:
    return "a file on a FAT volume must be smaller than 4 GiB";
  case error::read_only:
    return "the file, the volume or the disk can only be read";
  case error::invalid_argument:
    return "the program asked for something impossible, or used a file that it opened before "
           "the volume was mounted again";
  case error::needs_repair:
    return "the volume was not unmounted properly the last time: it needs a repair before "
           "anything can be written";
  case error::writes_lost:
    return "the disk failed to save, and what was written last may be lost: mount the volume "
           "again, repair it, and write that again";
  case error::reads_copy:
    return "the disk has lost a part of what says where its files are, and the copy of it may be "
           "older: mount_from_copies() reads the files by the copy, to save them elsewhere";
  }
  return "unknown error";
}

// The codes as details of a vtr failure (decision 0096), for a caller that throws one.
inline constexpr error_domain fat_error_domain{
    "fat", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return fat_error_domain; }

constexpr errc to_errc(error why) noexcept {
  switch (why) {
  case error::io:
  case error::writes_lost:
  case error::reads_copy:
    return errc::io_failure;
  case error::not_fat:
  case error::unsupported:
    return errc::unsupported;
  case error::corrupt:
    return errc::malformed;
  case error::not_found:
    return errc::not_found;
  case error::exists:
    return errc::exists;
  case error::not_empty:
    return errc::not_empty;
  case error::no_space:
    return errc::no_space;
  case error::too_large:
    return errc::out_of_range;
  case error::read_only:
  case error::needs_repair: // until then nothing can be written
    return errc::read_only;
  case error::not_dir:
  case error::is_dir:
  case error::invalid_name:
  case error::invalid_argument:
    break;
  }
  return errc::invalid_argument;
}

template <class T>
using result = std::expected<T, error>;

} // namespace vtr::fat
