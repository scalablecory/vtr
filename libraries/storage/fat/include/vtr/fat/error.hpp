// What an operation of a FAT volume, its checker or format() fails with, and a text for each.
#pragma once

#include <cstdint>
#include <expected>

namespace vtr::fat {

// Why an operation failed. After io, try again; after writes_lost, never.
enum class error : std::uint8_t {
  io = 1,      // the device failed a request; the volume still has what it was to write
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
  invalid_argument, // a bad path or offset, a lease with no room, a handle of an earlier mount
  needs_repair,     // found dirty at mount: writes wait for repair() (check.hpp)
  writes_lost,      // a flush failed after file data had left the cache: what was written since
                    // the last sync() that succeeded may be lost, and nothing more is written
                    // until a new mount (volume::abandon(); decision 0241)
};

// What happened, for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::io:
    return "the disk failed to read or write: see that it is still connected, and try again";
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
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, error>;

} // namespace vtr::fat
