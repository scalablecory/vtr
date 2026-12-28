// What a drive refuses, beside the failures of its device, its partition table and its volume,
// with a text for a person.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::drive {

// Why a drive cannot do what it was asked. Those from nothing_known to first_copy_damaged come
// from opening it, and then nothing was written.
enum class error : std::uint8_t {
  no_medium,            // no card or disk is there, or it went away
  nothing_known,        // no volume and no table; only a small part of the disk was looked at
  other_partitions,     // a table, and no partition of it holds this file system
  empty_table,          // a table without partitions
  lost_table,           // a copy of a table, and its beginning is gone
  other_fat,            // a FAT volume, for a drive that wants another file system
  other_exfat,          // the same with exFAT
  other_ntfs,           // the same with NTFS
  other_contents,       // bytes that nobody here knows
  which_partition,      // two or more may be meant: say which, by its name
  no_such_partition,    // none has the name that was asked for
  first_copy_damaged,   // the table was read from its second copy, which may be old
  needs_repair,         // the volume needs one, and nothing shows that it is this program's
  too_long,             // the file does not fit the memory given to load()
  changed,              // after a failed flush the file is shorter than it was
  closed,               // volume() of a drive that is not open
  unsuitable_alignment, // the device wants buffers at multiples of more than 4096 bytes
  no_card_detect,       // changed() in a slot without the wire that tells of a card
  was_away,             // the medium was taken out, or changed, since the drive was opened
  may_hold_files,       // erase_and_format(): something is written there, and nobody knows what
  not_as_shown,         // erase_partition(): not the partition that partition_to_erase() gave
  first_block_lost,     // the volume's first block is lost, and only an old copy speaks of one here
  file_table_lost, // a part of FAT's table is, and only the second table says how a file goes on
  copy_unproven,   // a repair looked at such a copy, and it is not as a power cut leaves it
  beyond_repair,   // the volume cannot be opened, or no repair can tell which file is right
};

// What happened, for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::no_medium:
    return "no card or disk answers: see that it is in its place";
  case error::nothing_known:
    return "nothing known is on this disk: see that it is the right one";
  case error::other_partitions:
    return "this disk is divided into partitions, and none of them holds files that this "
           "program can use";
  case error::empty_table:
    return "this disk has a partition table without a partition in it";
  case error::lost_table:
    return "this disk was divided into partitions, and a part of the list of them is gone: a "
           "tool that repairs partition tables may bring it back";
  case error::other_fat:
    return "this disk holds a FAT volume, and the program wants another kind";
  case error::other_exfat:
    return "this disk holds an exFAT volume, and the program wants another kind";
  case error::other_ntfs:
    return "this disk holds an NTFS volume, as Windows makes them, and the program wants "
           "another kind";
  case error::other_contents:
    return "this disk holds something that this program does not know: see that it is the "
           "right one";
  case error::which_partition:
    return "more than one partition of this disk could be meant: the program has to name one";
  case error::no_such_partition:
    return "this disk does not have the partition that the program wants";
  case error::first_copy_damaged:
    return "the first copy of the partition table is damaged, and the second may be an old one: "
           "a tool that repairs partition tables can help";
  case error::needs_repair:
    return "the card was pulled out while something was written, and nothing shows that it is "
           "this program's: if it is yours, repair() it";
  case error::too_long:
    return "the file is longer than this program can take";
  case error::changed:
    return "the disk failed to save, and the file is shorter than it was: some of its end is "
           "lost";
  case error::closed:
    return "the drive is not open";
  case error::unsuitable_alignment:
    return "this device wants its memory in larger pieces than a drive has";
  case error::no_card_detect:
    return "this slot has no wire that tells when a card is put in";
  case error::was_away:
    return "the card was taken out meanwhile: save again what you were saving, "
           "it may not be on the card";
  case error::may_hold_files:
    return "this disk may hold somebody's files, or what is left of an earlier system: see that "
           "it is the right one before it is erased";
  case error::not_as_shown:
    return "this is not the partition that was shown before: look again at what would be erased";
  case error::first_block_lost:
    return "the disk has lost the block that says what is on it, and only an old copy of that is "
           "left: open_from_copies() reads its files by the copy, to save them elsewhere, and "
           "repair_from_copies() mends a disk that nobody else has used";
  case error::file_table_lost:
    return "the disk has lost a part of the list that says where its files are: repair() mends it "
           "when the second list is as new, and open_from_copies() reads by that one, to save the "
           "files elsewhere";
  case error::copy_unproven:
    return "the disk has lost a part of what says where its files are, and the copy of it does not "
           "fit the rest, so nothing was written: open_from_copies() reads the files by the copy, "
           "to save elsewhere those that are right";
  case error::beyond_repair:
    return "the files on the disk are damaged so that repair() cannot put them right: save "
           "elsewhere what load() still reads, and erase_and_format() makes the disk usable again";
  }
  return "unknown error";
}

// The codes as details of a vtr failure (decision 0096).
inline constexpr error_domain drive_error_domain{
    "drive", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return drive_error_domain; }

constexpr errc to_errc(error why) noexcept {
  switch (why) {
  case error::no_medium:
  case error::was_away:
    return errc::not_connected;
  case error::nothing_known:
  case error::no_such_partition:
    return errc::not_found;
  case error::lost_table:
  case error::first_copy_damaged:
  case error::changed:
  case error::beyond_repair:
    return errc::malformed;
  case error::needs_repair: // until then nothing can be written
    return errc::read_only;
  case error::too_long:
    return errc::out_of_range;
  case error::closed:
    return errc::closed;
  case error::which_partition:
    return errc::invalid_argument;
  case error::first_block_lost:
  case error::file_table_lost:
  case error::copy_unproven:
    return errc::io_failure;
  case error::other_partitions:
  case error::empty_table:
  case error::other_fat:
  case error::other_exfat:
  case error::other_ntfs:
  case error::other_contents:
  case error::unsuitable_alignment:
  case error::no_card_detect:
  case error::may_hold_files:
  case error::not_as_shown:
    break;
  }
  return errc::unsupported;
}

} // namespace vtr::drive
