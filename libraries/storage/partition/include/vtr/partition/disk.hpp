// Partitions by their names, for a program that has a disk or a card and wants a place of its own
// on it:
//
//   constexpr partition::new_partition parts[] = {{.name = "settings", .bytes = 1 << 20},
//                                                 {.name = "log"}};
//   co_await partition::make_table(card, parts, chance);           // writes only on a blank card
//   auto settings = co_await partition::open(card, "settings");    // a disk of its own
//   co_await block::write(settings, 0, bytes);                     // block/read_write.hpp
//
// `card` is any io::block_device. When it has no medium and has a find_medium(), as an SD card
// before its first use, that is called first, by each call of this header. **A partition that was
// opened before is then one of the card before, and writes to the new one:** drop what open() gave
// when a request says that the card is gone, and open again. `chance` is a random::entropy_source:
// a table and its partitions have numbers that no other disk has.
//
// **What may be written over.** make_table() makes a table on a disk on which nothing is, and goes
// on with one that it had begun. It finds that out by itself, and refuses the others. Only
// erase_whole_disk() writes over what somebody has, and by calling it the program says that a
// person wants that. repair() writes one of a table's two copies anew, from the other. What each
// condition is, and who else leaves a disk in which it is true, is in detail/make_table.hpp and
// detail/repair_table.hpp, beside the code.
//
// **When the power goes** in one of them, call it again, also when the disk cannot read the sector
// that was being written and says io_failure for it. (An erase_whole_disk() that did not return is
// to be said again by a person: make_table() may refuse the disk, or find its own old table still
// there, with what was in the partitions.) Until a new table is whole, block 0 says that it is
// not: no program takes the disk for one with partitions, or for one with a volume. Then all of it
// is there at once. Before the first write, the old one is.
//
// The disk never gets the program's memory, so a task may be destroyed on its way. Each call takes
// up to 132 KiB of pages in three pieces and gives them back, and goes on with one page for each
// piece when there are no more. What it was given (`parts`, the names in it, `chance`) has to stay
// until the call returns. No two of these at the same time on one disk, and nobody else may write
// to it.
//
// Every failure is thrown: what the disk throws, `out_of_space` (no_buffer_space) without a page,
// and this header's disk_error, whose texts are for a person.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/block/slice.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::partition {

// Why a call of this header did not do what it was asked for.
enum class disk_error : std::uint8_t {
  no_table,
  no_names,
  no_partition,
  same_names,
  too_many,
  first_copy_damaged,
  first_copy_unreadable,
  has_data,
  other_table,
  other_sizes,
  other_types,
  copies_differ,
  start_unreadable,
  place_in_use,
  bad_name,
  bad_size,
  too_small,
};

constexpr auto errors_of(disk_error) noexcept {
  return list_errors<disk_error>(
      "partition",
      {{disk_error::no_table, "this disk has no partition table"},
       {disk_error::no_names,
        "this disk has a partition table of the old kind, which has no names"},
       {disk_error::no_partition, "no partition of this disk has that name"},
       {disk_error::same_names, "more than one partition of this disk has that name"},
       {disk_error::too_many, "this disk has more partitions than this program can look through"},
       {disk_error::first_copy_damaged,
        "the first copy of the partition table is damaged and the second one is sound: repair() "
        "writes the first anew, or says why not. What is in the partitions is still there, and "
        "read_table() finds them"},
       {disk_error::first_copy_unreadable,
        "the first copy of the partition table cannot be read, and the second one is sound: "
        "repair() writes the first anew, or says why not. What is in the partitions is still "
        "there, and read_table() finds them"},
       {disk_error::has_data,
        "this disk is not blank: something is on it, or was, and a table is made only on a new "
        "one"},
       {disk_error::other_table,
        "this disk has a partition table already, with other partitions or none"},
       {disk_error::other_sizes,
        "this disk has a table with partitions of these names, in other sizes or places: another "
        "version of the program may have made it"},
       {disk_error::other_types,
        "this disk has a table with partitions of these names, and their types are others"},
       {disk_error::copies_differ,
        "the two copies of the partition table are sound and do not say the same: only a person "
        "can say which one is right"},
       {disk_error::start_unreadable,
        "the beginning of this disk cannot be read, and there is something behind it: nothing was "
        "written, try again"},
       {disk_error::place_in_use,
        "something else lies where the damaged copy of the partition table was, perhaps a boot "
        "loader: nothing was written. The other copy is sound, and read_table() finds the "
        "partitions"},
       {disk_error::bad_name,
        "a partition's name is empty, twice there, no UTF-8, has a control character, or is longer "
        "than 36 units of UTF-16 (a letter is one, an emoji two)"},
       {disk_error::bad_size,
        "a table has 1 to 32 partitions, each with a type, and only the last may be without a "
        "size"},
       {disk_error::too_small, "the partitions do not fit on this disk"}});
}
constexpr errc to_errc(disk_error why) noexcept {
  switch (why) {
  case disk_error::no_table:
  case disk_error::no_names:
  case disk_error::no_partition:
    return errc::not_found;
  case disk_error::has_data:
  case disk_error::other_table:
  case disk_error::other_sizes:
  case disk_error::other_types:
  case disk_error::same_names:
  case disk_error::copies_differ:
  case disk_error::place_in_use:
    return errc::exists;
  case disk_error::first_copy_damaged:
    return errc::malformed;
  case disk_error::first_copy_unreadable:
  case disk_error::start_unreadable:
    return errc::io_failure;
  case disk_error::too_many:
    return errc::unsupported;
  case disk_error::bad_name:
  case disk_error::bad_size:
    return errc::invalid_argument;
  case disk_error::too_small:
    break;
  }
  return errc::no_space;
}

// The most partitions that make_table() makes, and that the calls of this header look through.
inline constexpr std::size_t most_partitions = 32;

// A partition to be made. They lie one behind the other, each at a whole MiB.
struct new_partition {
  std::string_view name;   // UTF-8, at most 36 units of UTF-16
  std::uint64_t bytes = 0; // rounded up to whole blocks; 0, in the last one: what is left
  guid type = type_guid::program_data;
};

// New partitions as they are without a word from the program: the first MiB of each is zeros.
struct leave_empty {};

// What make_table() takes as its last argument.
template <class P, class D>
concept partition_preparer =
    std::same_as<P, leave_empty> || requires(P& prepare, block::slice<D>& part) {
      { prepare(part, std::string_view()) } -> std::same_as<task<void>>;
    };

// Makes a table with these partitions on a disk on which nothing is. When the disk has a table with
// just these (names, order, sizes and types), it changes nothing: so a device calls it each time
// that it starts. That one of that table's copies is damaged does not matter here; see repair().
// Of a last partition without a size any size will do: the card may be a copy of a smaller one.
//
// `prepare(part, name)` writes what a new partition has to hold before anybody finds it, a file
// system or a vtr::kept value. It is called for each of them, on a disk that ends where the
// partition does and begins with a MiB of zeros, and before the table is there. When the power
// goes, or it throws, the next call does all of it again: so there is never a table without it.
// It is not called for a table that is there already.
//
// "Nothing" is what find_data.hpp finds of it: a disk that was used may have its last bytes at
// places that are not looked at. **Most cards that are sold are not blank:** they have a FAT or
// exFAT volume, and are refused (has_data, other_table) until a person says that it may go.
// Throws: `state_conflict` for a disk that is not blank (has_data) or has another table
// (other_table, other_sizes, other_types), with nothing written; `malformed_data` with
// partition::error for a table that is damaged beyond both copies; `invalid_argument` (bad_name,
// bad_size), `out_of_space` (too_small); `io_failure` (start_unreadable), or when `chance` has
// none; what `prepare` throws; and as said above.
template <io::block_device D, random::entropy_source E, class Prepare = leave_empty>
[[nodiscard]] task<void> make_table(D& disk, std::span<const new_partition> parts, E&& chance,
                                    Prepare prepare = {})
  requires partition_preparer<Prepare, D>;

// The same on any disk: **all that is on it is lost.** For a person who was told what is there, and
// has said that it may go. What lay in the middle of the disk is not written over, and is no
// partition's; only the first MiB of each new one is empty. When it was cut off, the person has to
// say it again: make_table() goes on with it where it can.
// Throws: as make_table(), without the state_conflicts and start_unreadable.
template <io::block_device D, random::entropy_source E, class Prepare = leave_empty>
[[nodiscard]] task<void> erase_whole_disk(D& disk, std::span<const new_partition> parts, E&& chance,
                                          Prepare prepare = {})
  requires partition_preparer<Prepare, D>;

// The partition with that name, as a disk of its own; `disk` outlives it. It is there also when the
// table's second copy is damaged. When the first one is, this throws: a table with one copy left is
// one accident away from none.
// Throws: `state_conflict` (no_table, no_names, no_partition, same_names, too_many);
// `malformed_data` (first_copy_damaged), or with partition::error for a table without a sound copy;
// `io_failure` (first_copy_unreadable); and as said above.
template <io::block_device D>
[[nodiscard]] task<block::slice<D>> open(D& disk, std::string_view name);

// The table of a disk, for a program that shows what is there. A disk without one gives a table of
// kind::none.
// Throws: `malformed_data` with partition::error for a table without a sound copy; and as said
// above.
template <std::size_t MaxPartitions = most_partitions, io::block_device D>
[[nodiscard]] task<table<MaxPartitions>> read_table(D& disk);

// What a disk without a table seems to hold, for a text to a person (identify.hpp). It reads at
// most 68 blocks, and is no permission to write there.
// Throws: as said above.
template <io::block_device D>
[[nodiscard]] task<contents> identify(D& disk);

// What repair() has done.
enum class repaired : std::uint8_t { nothing, first_copy, second_copy };
[[nodiscard]] constexpr const char* describe(repaired what) noexcept {
  switch (what) {
  case repaired::nothing:
    return "both copies of the partition table are sound";
  case repaired::first_copy:
    return "the first copy of the partition table was damaged, and is written anew";
  case repaired::second_copy:
    return "the second copy of the partition table was damaged, and is written anew";
  }
  return "unknown";
}

// Writes the damaged one of a GPT's two copies anew, from the sound one, which it does not write
// to. The table then says what the sound copy says; no partition is touched. A device may call it
// each time that it starts, and goes on when it throws: open() says whether it can.
//
// It refuses where a person has to look: when both copies are sound and differ, and when what lies
// in the damaged one's place is not a damaged copy but something else, which is so when a block has
// more than 8 bytes that are neither blank nor the copy's. A block that cannot be read, twice, is a
// damaged one: many a drive can read it again once it is written. A table whose block 0 is gone is
// not found here (no_table, or what the disk throws): make_table() writes that anew when it finds
// the second copy of just its own table.
// Throws: `state_conflict` (no_table, copies_differ, place_in_use; too_many for a table of over
// 64 KiB), `malformed_data` with partition::error when neither copy is sound, all with nothing
// written; and as said above.
template <io::block_device D>
[[nodiscard]] task<repaired> repair(D& disk);

} // namespace vtr::partition

#include <vtr/partition/detail/make_table.hpp>   // IWYU pragma: export
#include <vtr/partition/detail/repair_table.hpp> // IWYU pragma: export
