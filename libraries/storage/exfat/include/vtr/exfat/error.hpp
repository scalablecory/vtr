// What an operation of an exFAT volume, its checker or format() fails with, and a text for each.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/core/failure.hpp>

namespace vtr::exfat {

// Why an operation failed. After io, try again; after writes_lost, never.
enum class error : std::uint8_t {
  io = 1,      // the device failed a request; the volume still has what it was to write. When a
               // sector is lost for good: volume::mount_from_copies() reads the files around it
  not_exfat,   // sector 0 is not exFAT's (whatever sector 12, the backup, holds), or it is
               // and both boot regions have a field out of range or a wrong checksum
  unsupported, // a sector size other than the device's, a revision other than 1.x, an
               // up-case table with more mappings than the caller's room, a critical
               // primary entry in the root this library does not know (8.2)
  corrupt,     // a structure that cannot be right (a cluster out of range, a bad table)
  not_found,
  exists,
  not_dir,
  is_dir,
  not_empty,
  no_space, // no free cluster
  invalid_name,
  too_large,        // an offset past 2^63
  read_only,        // also after an unmount() that failed at its last step
  invalid_argument, // a bad path or offset, a lease with no room, moving a directory into
                    // itself, a handle of an earlier mount, any call on a volume that is not
                    // mounted
  needs_repair,     // found dirty at mount: writes wait for repair() (check.hpp)
  writes_lost,      // a flush failed after file data had left the cache: what was written since
                    // the last sync() that succeeded may be lost, and nothing more is written
                    // until a new mount (volume::abandon(); decision 0241)
  reads_copy, // the main boot region is lost, and only the backup speaks of a volume here. The
              // disk may hold something else by now, so only volume::mount_from_copies()
              // reads by it, and only repair_from_copies() (check.hpp) writes; from that one:
              // the disk is not the backup's, or the main region can be read again
};

// What happened, for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::io: // `drive` gives this text too: its call is open_from_copies()
    return "the disk failed to read or write: see that it is still connected, and try again; if it "
           "goes on, a part of it is lost: the call that ends in from_copies() reads the rest";
  case error::not_exfat:
    return "no exFAT volume was found here: the disk may be empty, or hold another file system";
  case error::unsupported:
    return "this kind of exFAT volume, or something on it, is not supported";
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
    return "the volume is full";
  case error::invalid_name:
    return "that name cannot be used on an exFAT volume";
  case error::too_large:
    return "a file cannot be that large";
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
    return "the disk has lost the sector that says what is on it, and only an older copy of that "
           "is left: mount_from_copies() reads its files by the copy, to save them elsewhere";
  }
  return "unknown error";
}

// The codes as details of a vtr failure (decision 0096), for a caller that throws one.
inline constexpr error_domain exfat_error_domain{
    "exfat", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return exfat_error_domain; }

constexpr errc to_errc(error why) noexcept {
  switch (why) {
  case error::io:
  case error::writes_lost:
  case error::reads_copy:
    return errc::io_failure;
  case error::not_exfat:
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

} // namespace vtr::exfat
