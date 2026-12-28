// A card, a stick or a disk with the volume on it, for a program that keeps files there
// (decision 0245). This is the part that does not depend on the file system: a program includes
// <vtr/fat/drive.hpp> or <vtr/exfat/drive.hpp>, which make `fat::drive` and `exfat::drive` of it.
//
//   vtr::fat::drive drive(card, {.ours = "/cellar-weather.csv"});
//   co_await drive.append("/cellar-weather.csv", line);
//
// A drive that is not open opens itself for each call, and closes after it: it looks for the
// medium, finds the volume, mounts it, works, and unmounts. Nothing is remembered, so the card
// may be another one the next time. open() keeps it open until close(), for a program that
// writes often. After a failure of the device the drive is closed, whoever opened it, and the
// next call looks for the medium again.
//
// A medium that was away from an open drive, though it is the same one, may have been at a PC. So
// nothing that was read or written before is used after that: the first call then throws was_away,
// or no_medium while the place is empty, and has closed the drive. A program that tries once more
// has the card as it is now. An append() that throws it may have added its bytes before.
//
// Every failure is thrown. The kinds go with the codes (drive::error, the volume's error, and
// partition::error, each with a text for a person in what()):
//  - io_failure: the device failed (io::raise_block_failure), the volume's `io` and
//    `writes_lost`, no_medium and was_away; first_block_lost, file_table_lost and copy_unproven,
//    of a card that has lost a block (repair());
//  - state_conflict: nothing_known, no_such_partition, needs_repair, closed; the volume's
//    not_found, exists, read_only;
//  - malformed_data: lost_table, first_copy_damaged, changed, beyond_repair; a damaged table or
//    volume;
//  - out_of_space: a full volume, and errc::no_buffer_space without memory for opening it;
//  - invalid_argument: the others, among them a disk that holds something else.
// What the device throws in find_medium(), and out_of_space for a refused coroutine frame,
// pass through. A drive that the call had opened is closed then, without a write.
//
// Several coroutines may use one drive: a call that comes while another one runs waits for its
// turn, in the order in which they came (turns.hpp), so nobody needs a lock. turn() is that wait
// with a stop token. Once a call has begun it cannot be canceled. The path, the bytes and the
// memory that a call was given stay as they are until it returns. What a program does with volume()
// has no turn: no call may run meanwhile.
//
// Memory: while it is open, from alloc::pages: the file system's sectors and a page. A repair takes
// its bitmap for as long as it runs, and a listing has its own. Without the memory a call throws,
// and has written nothing. The memory goes back at the end, except after a device shut down: it may
// write to its last buffers still (`closed`; usb/host.hpp), so they are never used again, nor given
// back.
//
// The bodies are in detail/open_impl.hpp, detail/erase_impl.hpp and detail/files_impl.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/drive/clock.hpp> // IWYU pragma: export
#include <vtr/drive/detail/cause.hpp>
#include <vtr/drive/detail/medium.hpp>
#include <vtr/drive/detail/page_memory.hpp>
#include <vtr/drive/detail/window.hpp>
#include <vtr/drive/erase.hpp>   // IWYU pragma: export
#include <vtr/drive/error.hpp>   // IWYU pragma: export
#include <vtr/drive/listing.hpp> // IWYU pragma: export
#include <vtr/drive/turns.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::drive {

// What a drive is told about the card that it wants. The texts outlive the drive.
struct options {
  // A file in the first directory that shows that a card is this program's. A volume on which
  // a write was broken off is repaired without a question when this file is there. **Its name is
  // all that tells whose the card is: take one that no other program gives a file.** Empty: a
  // person has to say repair(). So it is until the file is on the card, too: a program that uses
  // other people's cards makes it as soon as one is put in, with `append(ours, "")`.
  std::string_view ours{};
  // The name of the partition, as the table has it (u"data"; a GPT, since an MBR has no names).
  // Empty: the only one that holds this file system.
  std::u16string_view partition{};
  // For a drive with a clock: how far the place is ahead of UTC (60 in Paris in winter, -300 in
  // New York), since the dates on a card are local.
  std::int16_t minutes_east = 0;
};

// How open() mounts the volume.
struct open_options {
  bool read_only = false; // writes nothing, not even that the volume is in use
};

// What list() leaves out.
struct list_options {
  // The most entries that it gives. A card that comes from anywhere can have a hundred thousand in
  // one directory; a screen has a few lines.
  std::size_t at_most = SIZE_MAX;
};

// What look() found, for any_drive.
struct volumes_there {
  unsigned own = 0, other = 0; // volumes that could be meant, by their first block
  unsigned damaged = 0;        // partitions for files whose first block is no volume's
  std::uint64_t bytes = 0;     // the size of what a new volume would take
};

// `System` is the file system: fat/drive.hpp has one, and says what each member is. `Clock` gives
// the dates of files, or is no_clock.
template <io::block_device D, class System, class Clock = no_clock>
class basic_drive {
  static_assert(
      detail::finds_medium<D> || detail::keeps_medium<D>,
      "a drive has to know how this device finds a card that was put in: give the device "
      "`vtr::task<vtr::io::result<void>> find_medium(vtr::io::cancel_token);`, or, when its "
      "medium cannot be changed, `static constexpr bool medium_stays = true;`");
  using window_type = detail::window<D>;
  using volume_error = typename System::error;
  using cause = detail::cause<volume_error>;
  template <class T>
  using step_result = detail::step_result<T, volume_error>;

public:
  using volume_type = typename System::template volume<window_type>;
  using report_type = typename System::repair_report;

  // `device` outlives it. Nothing is asked of the device before the first call.
  explicit basic_drive(D& device, options how = {}) noexcept
    requires std::same_as<Clock, no_clock>
      : window_(device), ours_(how.ours), partition_(how.partition) {}
  // `clock` outlives it. A file that a call makes or changes gets the time at which that call
  // began. While the clock was never set (it is before 1980) dates stay as they are.
  basic_drive(D& device, Clock& clock, options how = {}) noexcept
    requires drive::clock<Clock>
      : window_(device), ours_(how.ours), partition_(how.partition),
        time_{&clock, how.minutes_east} {}
  basic_drive(const basic_drive&) = delete;
  basic_drive& operator=(const basic_drive&) = delete;
  // As forget(). No call may run or wait, changed() included (it panics): the device outlives the
  // drive, and the drive its calls.
  ~basic_drive() {
    if (!turns_.idle())
      vtr::panic("a drive was destroyed while a call on it runs or waits");
    if constexpr (detail::tells_of_medium<D>)
      seen_.must_not_wait();
    drop();
    if (window_.may_hold_memory())
      memory_.leak();
  }

  // --- the medium ---

  // Opens it until close(). Does nothing on an open drive, except that one that only reads is
  // opened again for writing when that is asked for now.
  //
  // It asks the device's find_medium() only when the device has no medium, or fails at the
  // first look: a medium that is there costs no request. Then it takes the volume on the whole
  // device, or the only partition that holds one; the start-up partition of a PC is not counted.
  // Beside a partition that is meant for files and cannot be read, it takes one only with the
  // options::ours file on it, or by options::partition; else it throws which_partition.
  // A volume on which a write was broken off is repaired if it is this program's
  // (options::ours); else it throws needs_repair, and nothing was written. A card on which the
  // first use of all was broken off can be left so: marked, and without the file.
  //
  // An open drive whose medium was away since the last call forgets what it had read of it, and
  // the call goes on with the medium that is there, as on a closed drive: with this one, the same
  // or another. Throws was_away when that would hide a loss: a medium that goes away in the middle
  // of a call (what the call had to do may be on it, or not), after a use of volume(), and for a
  // read() that is not at a file's beginning. And for a remove() and a keep(), also when the same
  // medium is back: their name came from the one that was there, and on another the file of that
  // name can be somebody else's. Then the drive is closed. On a closed drive a call takes the
  // medium that it finds, whichever it is: nothing can be known of an exchange there.
  task<void> open(open_options how = {});

  // **For a person who wants to save what is left on a failing card.** Opens the drive until
  // close(), to be read only, and gives also what an old copy says: the volume whose first block is
  // lost (first_block_lost), and files whose place in FAT's table is (file_table_lost). **Such a
  // file's bytes can be another's, and nothing tells which.** Nothing else reads by a copy, and
  // this never writes. An open drive is closed first, as by close(). The next medium that is put in
  // is opened as by `open({.read_only = true})`.
  task<void> open_from_copies();

  // Unmounts the volume. When it throws, the drive is closed all the same, and what volume()'s
  // user wrote since the last sync() may be lost: was_away says that it is, and only after a use
  // of volume(). Does nothing on a closed drive.
  task<void> close();

  // Ends the mount without a write, as when the card was pulled out; what was not synced is
  // lost. No call may be running (it panics). Does nothing on a closed drive.
  void forget() noexcept {
    VTR_ASSERT(!turns_.taken());
    drop();
    read_copy_ = false;
  }

  // Waits until a card is put in, and tells each one once: the first may be in its place already,
  // and the same one counts again when it was taken out. False when `stop` was requested. For one
  // coroutine that greets cards; it has no turn, so others use the drive meanwhile:
  //
  //   while (co_await drive.changed(stop))
  //     co_await greet(drive); // it catches what the calls throw
  //
  // It asks the card nothing: one that cannot be used is told too, and the calls say why. After
  // one that failed it does not tell the same card again, but waits for the next.
  //
  // On a drive that is held open the next call lets go of the volume that went away and opens the
  // drive anew, on the card that is there. What volume()'s user had not synced is lost with it.
  //
  // For a device that has medium_sign() (sd::card in a slot with a card detect, usb::stick);
  // another one does not compile. Throws `invalid_argument` (no_card_detect) when only the board
  // knows that the wire is missing.
  task<bool> changed(io::cancel_token stop);

  // For any_drive only. What is on the medium, of this file system and of `Other`, another
  // `System`. look() closes the drive without a write, and throws what the device and the memory
  // do. `may_be_unreadable`: a medium that is there and fails its reads has no volumes.
  // `asks_copy`: what a lost first block's copy names counts. Not for who is about to erase.
  template <class Other>
  task<volumes_there> look(bool may_be_unreadable = false, bool asks_copy = false);
  // Whether open() was asked for that, or it was open_from_copies(), and which.
  [[nodiscard]] bool only_reads() const noexcept {
    return open_ && volume_.read_only() && !only_to_read_;
  }
  [[nodiscard]] bool opened_from_copies() const noexcept { return open_ && by_copies_ != nullptr; }
  // Whether the next call would go on with another medium than the one that the drive is open on.
  // That call, with none between, does not ask the device again.
  task<bool> would_go_on();

  // Waits until no call runs, for a program that may have to stop meanwhile. Gives false when
  // `stop` was requested first, at the latest when the call that runs then has ended.
  //
  //   if (co_await drive.turn(stop))
  //     co_await drive.append(log, line); // it does not wait
  //
  // The turn is for the next call, with no other await before it.
  [[nodiscard]] turns::awaiter turn(io::cancel_token stop) noexcept { return turns_.wait(stop); }

  [[nodiscard]] bool is_open() const noexcept { return open_; }

  // Repairs the volume that is there, whosever it is: **for a person who has said that the card
  // is theirs.** It frees what no file has, cuts a file whose end is broken, and formats nothing.
  // A drive that open() has opened for reading only throws the volume's read_only.
  //
  // **A volume that writes never reads from a copy, and a volume that reads from a copy never
  // writes.** A card can lose the block that was being written when the power went. The file
  // systems have some blocks twice, and the second one can be old, or of a volume that is no more.
  // A lost sector of FAT's table is written again from the second table when that is what a cut
  // leaves: by this call, and by those that repair by themselves (on a volume of up to 1,048,576
  // clusters, a card of 32 GB; else they throw file_table_lost). last_repair() names the files that
  // only the second table could place. When the second table is not so, they throw copy_unproven,
  // no file was changed, and repair() has closed the drive. The first block of a volume none of
  // them writes: first_block_lost.
  task<void> repair();
  // The same for a person who has also said that **nobody else has used this card since**: also the
  // lost first block of a FAT32 or an exFAT volume is written from its copy. It looks first at the
  // whole volume, and for the marks of another owner; copy_unproven, and nothing was written, when
  // something does not fit. An open drive is closed first, and stays open for writing afterwards;
  // when it throws, the drive is closed.
  task<void> repair_from_copies();
  // Whether the last call that opened the volume, or could not, has met a block that is lost and
  // has such a copy: for a program that wants to tell a person that the card is failing.
  [[nodiscard]] bool reads_copy() const noexcept {
    return open_ ? volume_.reads_copy() : read_copy_;
  }

  // What the last repair changed, also one that a call made by itself, and only once: nothing
  // when there was none since the last question.
  std::optional<report_type> last_repair() noexcept { return std::exchange(report_, std::nullopt); }

  // **Erases a blank medium, or a disk or card whose one partition for files is FAT, exFAT or NTFS,
  // with everything on it**, and makes a new, empty volume there. A disk of a Windows computer in a
  // USB adapter is such a disk, and so is a Raspberry Pi's card: its start-up partition goes, and
  // the Pi no longer starts from it. For a person who has said that the card may be erased; who
  // wants to ask first which one it is, begins with partition_to_erase(). It also takes a disk with
  // such a volume and no table of partitions, a table without a partition, and what a format of
  // this project that was cut off has left. No other partition is written. It leaves the
  // options::ours file on the new volume, empty.
  //
  // **Everything else it refuses**, and has written nothing: more than one partition that could be
  // meant (which_partition), only others (other_partitions), a table that is damaged or of which a
  // part is gone (lost_table and the table's own errors), and whatever it does not know
  // (may_hold_files). That is also a volume that does not hold together, such as one that is
  // damaged at its beginning or of which only the first block is left; one beside which another
  // system has written its mark, such as a RAID's member (partition::find_foreign_mark()); and one
  // in a partition whose type is not for files. Then a person has to say more, with
  // erase_partition() or erase_whole_disk().
  //
  // **What it takes for blank, it has looked at** (partition::find_data()): the first 16 MiB and
  // the last 2 MiB, where one byte that is written is enough, and 128 KiB at each power of two and
  // at 128 places in between. That is up to 39 MiB of reading: half a second for a card on a fast
  // bus, 15 s over SPI at 2.5 MB/s. On a card with a volume it reads 40 to 60 blocks instead.
  // **Not seen** is what lies only between those places behind 16 MiB that are blank.
  // Between that look and the first write nobody can change the card unnoticed: it throws was_away.
  task<void> erase_and_format(typename System::format_options how = {});
  // The same for somebody who waits and may think better of it: false, and nothing is written,
  // when `look.stop` was requested before the first write, also before the call. With
  // may_hold_files `*look.out_found` says where it has met something, and else it is empty.
  task<bool> erase_and_format(typename System::format_options how, look_options look);

  // **Erases one partition, whatever is in it and whatever its type**, and makes a volume there:
  // the one that options::partition names, or without a name the only one of the table. For a
  // person who has seen which it is:
  //
  //   const auto there = co_await drive.partition_to_erase();
  //   if (co_await agrees(there)) // its number, its name, its size, and what is in it
  //     co_await drive.erase_partition(there);
  //
  // partition_to_erase() writes nothing, and closes an open drive first, as close() does. On a
  // partition whose beginning is blank it looks as erase_and_format() does, until `stop`: then
  // `holds` is not_read, as it is for a partition that cannot be read. Both throw
  // which_partition for several without a name, or two of that name; no_such_partition; for a
  // partition from which a PC starts, unless it is named, other_partitions; and what
  // erase_and_format() throws for a damaged table. erase_partition() looks again, and throws
  // not_as_shown when it finds another partition than `shown`, another first block in it or other
  // contents, and for one of a card that was away meanwhile, if the device can tell. It writes no
  // block outside of the partition: the table keeps the type that it gives it, and a PC may not
  // show a volume in one of a type for Linux.
  task<partition_there> partition_to_erase(io::cancel_token stop = {});
  task<void> erase_partition(partition_there shown, typename System::format_options how = {});

  // **Erases the whole device**, all partitions and what is in them, and makes one volume of it.
  // For a person who has said just that. Refused with no_such_partition when options::partition has
  // a name. A block that cannot be read does not stop it, one that cannot be written does.
  //
  // When it or erase_partition() is cut off at its first writes, the medium can still hold what it
  // held. erase_and_format() may refuse that, and then the person has to say it again; it may also
  // take it, for the first write is the one that marks the medium as a format's.
  task<void> erase_whole_disk(typename System::format_options how = {});

  // The space that is free, counted on the card: the first time after it is opened, a call reads
  // the whole table of it, which takes a large card some tenths of a second. A card that was not
  // unmounted may have more, which a repair finds. Writes nothing on a closed drive.
  task<std::uint64_t> free_bytes();

  // --- files ---
  // A path is as the volume takes it: "/logs/today.txt". Only make_directory() makes one. A file
  // that is marked read-only, as cameras protect a picture, is not changed and not removed: the
  // calls throw the volume's read_only.

  // Adds `bytes` at the end of a file, which it makes if there is none. They are safe when it
  // returns. When it throws, the file has what it had, and perhaps some or all of `bytes`, or is
  // there and empty. A power cut during a later append can cost them on a card that leaves half
  // a sector written: the file's new length may come out too small (README, "Known hazards").
  task<void> append(std::string_view path, std::span<const std::byte> bytes);
  task<void> append(std::string_view path, std::string_view text) {
    return append(path, std::as_bytes(std::span(text)));
  }

  // Makes `bytes` the whole contents of a file. They are safe when it returns; until then, and
  // after a power cut or a pull in the middle, load() gives the old contents or the new ones,
  // never a mixture. The volume needs room for both. For settings, and not for films.
  //
  // The new file is written under another name beside the old one, `<name>.1A2B3C4D.new`, and
  // takes its place at the end. **After a cut a PC may show only that one**, with all of the
  // bytes, until the next keep() gives it its name.
  task<void> keep(std::string_view path, std::span<const std::byte> bytes);
  task<void> keep(std::string_view path, std::string_view text) {
    return keep(path, std::as_bytes(std::span(text)));
  }

  // Reads a whole file into `memory`, and gives the part of it that was filled; nothing when
  // there is no such file. Throws too_long for a longer file: `memory` is the limit on what a
  // stranger's file may cost. On a closed drive nothing is written to the medium.
  task<std::optional<std::span<std::byte>>> load(std::string_view path,
                                                 std::span<std::byte> memory);
  task<std::optional<std::string_view>> load(std::string_view path, std::span<char> memory);

  // Reads a part of a file, from its byte `at` on: as much as `memory` (not empty) has room for, or
  // up to the file's end. Nothing at the end and behind it, and when there is no such file. For a
  // file that is longer than the memory:
  //
  //   for (std::uint64_t at = 0; const auto part = co_await drive.read(film, at, memory);
  //        at += part->size())
  //     co_await show(*part);
  //
  // On a closed drive each part finds the card anew, and nothing is written; open() it first to
  // read a long file. After a cut in a keep() it reads, as load() does, the whole file beside, and
  // checks all of it for each part: too_long for one of more than 16 MiB.
  task<std::optional<std::span<std::byte>>> read(std::string_view path, std::uint64_t at,
                                                 std::span<std::byte> memory);
  task<std::optional<std::string_view>> read(std::string_view path, std::uint64_t at,
                                             std::span<char> memory);

  // The files and directories in a directory ("/" is the first one), in any order; none when it is
  // not there. The list is in memory of its own (listing.hpp). A file that a cut in a keep() left
  // beside its name is in it under the name that it has. An entry whose name cannot be a part of a
  // path (a "/" in it, a damaged one) is left out, and is_whole() is false. Writes nothing on a
  // closed drive. After open_from_copies(), to save the files, each says own_name(), the name to
  // load and to save it by, and whether it may_be_deleted.
  task<listing> list(std::string_view path, list_options how = {});

  // Makes a directory, and those above it that are missing; does nothing when it is there. It is
  // safe when it returns. After a power cut each of them is there and empty, or not there. Throws
  // the volume's not_dir when a file has one of the names.
  task<void> make_directory(std::string_view path);

  // Removes a file, or a directory that is empty, and says whether there was one. That is safe when
  // it returns; until then, and after a power cut in the middle, the file is there with all that it
  // had, or it is gone. What a cut in a keep() left beside the file goes too.
  task<bool> remove(std::string_view path);

  // Whether a volume is there with that file on it. False, too, for a disk that holds anything
  // else, or nothing; it throws when the device fails or no medium is in it. Reads only, on a
  // closed drive. To choose among sticks: usb/stick.hpp's `wanted`.
  task<bool> holds(std::string_view path);

  // The volume of an open drive, for all that these calls do not do. Good until close(),
  // forget(), or a call that throws a failure of the device. A call can mount it again after a
  // failed flush, or when the one before it had no memory: a file or a place in a directory
  // from before then says invalid_argument, and is to be opened anew.
  //
  // Over an sd::card, once a request of the volume has failed, all of them do until the next call
  // of the drive, which looks whether the card was away: `co_await drive.open()` will do. When it
  // was, a call throws was_away, since what was not synced is lost; open() opens the drive anew.
  // Throws: `state_conflict` (closed) when the drive is not open.
  [[nodiscard]] volume_type& volume() {
    if (!open_)
      detail::raise_by_code(error::closed);
    lent_ = true;
    return volume_;
  }

protected:
  volume_type volume_; // mounted on window_ while open_

private:
  // One public call, which begins with `co_await turns_.wait();`. Left by an exception, it closes
  // what it had opened.
  class call {
  public:
    explicit call(basic_drive& of) noexcept : of_(&of) {
      of.turns_.take();
      of.window_.stop_at_failure(false);
      if (!of.open_) // else same_medium() has to know of it
        of.window_.forget_failure();
      of.time_.tell(of.volume_);
    }
    call(const call&) = delete;
    call& operator=(const call&) = delete;
    ~call() {
      if (opened && !done)
        of_->drop();
      // Such a device goes on by itself with a medium that was away. What volume()'s user has in
      // memory must not get to it, so after a failure nothing does until a call has looked.
      if constexpr (detail::counts_medium<D>)
        of_->window_.stop_at_failure(true);
      of_->by_person_ = false;
      if (std::exchange(of_->repair_failed_, false))
        ++of_->repair_failures_;
      of_->turns_.leave();
    }
    void of_person() noexcept { of_->by_person_ = true; }
    bool opened = false; // the drive was closed before
    bool done = false;   // nothing is left to clean up

  private:
    basic_drive* of_;
  };
  // Which volume that needs a repair is taken: one with the options::ours file, or any.
  enum class repairs : std::uint8_t { ours, any };
  // The clusters of the largest FAT volume of which a call makes sure by itself that a lost sector
  // of the table may come from the second one: it reads the volume once more. A card of 32 GB.
  static constexpr std::uint32_t most_proven = 1u << 20;

  // When `tries` calls had a repair that nobody asked for and that failed, only one of so many
  // calls tries it again.
  static constexpr unsigned rests = 16;
  // The sectors that are remembered for send_again(). One failed call leaves at most those of the
  // volume's cache, and the next one that writes sends them first or fails with them. Only
  // repair_from_copies() does not, so after two that failed there can be more: those are left out,
  // as all are on a device that does not know its medium.
  static constexpr std::size_t most_unsafe = 16;
  static constexpr int tries = 5;                 // to get one change safe
  static constexpr std::size_t work_bytes = 4096; // after the volume's sectors:
  static constexpr std::size_t name_bytes = 1024; // the path of a file beside, then a buffer
  static constexpr std::size_t suffix_bytes = detail::beside_bytes;
  // Files beside one name: keep() leaves one or two, whatever cuts it. More are `corrupt`, since
  // each costs a look through the directory, and a stranger's may be full of them.
  static constexpr unsigned most_beside = 8;
  static constexpr std::size_t page_bytes = 4096;         // where alloc::pages' memory begins
  static constexpr std::uint32_t most_at_once = 1u << 30; // of bytes in one lease
  // What a format writes at once, and the look before it reads: one block after another takes
  // minutes on a large card.
  static constexpr std::size_t look_bytes = 16 * page_bytes;
  // The longest file beside a name that read() checks: one that a stranger made costs no more.
  static constexpr std::size_t most_checked = std::size_t{16} << 20;

  // open_impl.hpp
  void drop() noexcept;
  bool take_memory(std::uint32_t block_size);
  std::span<std::byte> sectors() const noexcept {
    return memory_.bytes().first(memory_.bytes().size() - work_bytes);
  }
  std::span<std::byte> work() const noexcept { return memory_.bytes().last(work_bytes); }
  // The volume's error as the cause that a person can use: a medium that went away is said.
  cause why(volume_error error) const noexcept;
  cause device_failure(errc code) const noexcept;
  bool ends_mount(cause c) const noexcept;
  static bool may_try_again(cause c) noexcept;
  static bool says_other_contents(cause c) noexcept;
  // Whether it failed because only an unproven second table says how a file goes on.
  static bool is_unproven(cause c) noexcept {
    return c == cause(error::file_table_lost) || c == cause(error::copy_unproven);
  }
  // Each has a frame of its own only while it runs: together they are far larger than what the
  // calls keep during their work.
  //
  // The code that writes is far larger than the code that reads. So a call that only reads does not
  // name it, and a program without a call that writes does not link it: who may need a repair gives
  // `to_write`, and the two calls that leave a drive open set held_. In the same way only the calls
  // with "from_copies" in their names know how a volume is mounted by its copies: they set
  // by_copies_.
  struct writer { // what only a call that writes needs
    task<cause> (basic_drive::*mends)();
    void (basic_drive::*takes_unsafe)() noexcept;
    task<cause> (basic_drive::*sends)();
  };
  static const writer to_write; // repair_volume(), take_unsafe(), send_again()
  struct copy_reader {          // and what only a drive that reads by copies does
    task<std::expected<void, volume_error>> (*mounts)(volume_type&, window_type&,
                                                      std::span<std::byte>);
    task<bool> (basic_drive::*is_left_by_keep)(const typename System::entry_info&);
  };
  static const copy_reader the_copies;
  // begin(): without `writes` the call only reads, and ends with end_reading(), else with end().
  // `goes_on` for a call that belongs to the medium that was open, by the calls before it or by a
  // name that may be of it: it is not to go on with another one.
  [[gnu::noinline]] task<cause> begin(call& now, const writer* writes, bool goes_on = false);
  [[gnu::noinline]] task<cause> begin_held(bool goes_on);
  [[gnu::noinline]] task<cause> open_next();
  // `may_be_unreadable`: a first block that fails to be read is no reason to say no.
  [[gnu::noinline]] task<cause> same_medium(bool may_be_unreadable = false);
  [[gnu::noinline]] task<cause> end(call& now, cause so_far);
  cause end_reading(call& now, cause so_far) noexcept;
  // `writes` may be null when it opens for reading only: then nothing is repaired.
  [[gnu::noinline]] task<cause> open_volume(bool read_only, const writer* writes, repairs which);
  [[gnu::noinline]] task<cause> mount(bool read_only);
  [[gnu::noinline]] task<cause> mount_again();
  // A flush that failed may have lost what the volume wrote, and a disk can go on showing that. So
  // before anything takes the place of the volume that was mounted last, its sectors in question
  // go into unsafe_, and there they stay until send_again() has succeeded, a format has begun or
  // the medium is another one.
  //
  // Before each mount and each choice of what is erased: from here on seen_ names the medium that
  // is there now.
  void look_at_medium() noexcept {
    if (writer_ != nullptr)
      (this->*writer_->takes_unsafe)();
    if (!seen_.is_known(window_.device()))
      unsafe_count_ = 0;
    seen_.opened(window_.device());
  }
  void take_unsafe() noexcept;
  // On a volume that was just mounted for writing: has it write unsafe_ again.
  [[gnu::noinline]] task<cause> send_again();
  [[gnu::noinline]] task<cause> settle();
  [[gnu::noinline]] task<cause> put_down();
  // `asks_copy`: a volume whose first block cannot be read is taken by its copy with by_copies_,
  // and else is first_block_lost, or counted. Nobody who chooses what to erase asks a copy.
  template <class Other = void>
  [[gnu::noinline]] task<cause> find_volume(volumes_there* out_there = nullptr,
                                            bool asks_copy = false);
  [[gnu::noinline]] task<cause> is_shown_ours();
  [[gnu::noinline]] task<cause> find_medium();
  bool may_be_meant(const partition::partition_info& part) const noexcept;
  [[gnu::noinline]] task<cause> read_first_block(std::uint64_t at);
  std::span<const std::byte> first_block() const noexcept {
    return sectors().first(window_.geometry().block_size);
  }
  template <class Other>
  [[gnu::noinline]] task<cause> count_volumes(const partition::table<>& found,
                                              volumes_there& out_there, bool asks_copy);
  [[gnu::noinline]] task<cause> what_is_there();
  [[gnu::noinline]] task<cause> repair_volume();
  [[gnu::noinline]] task<cause> mend_from_copies();
  template <class Repair>
  [[gnu::noinline]] task<cause> run_repair(Repair repair);

  // copies_impl.hpp
  template <class Of>
  [[gnu::noinline]] task<bool> copy_says(std::uint64_t first, std::uint64_t count);
  template <class Other>
  [[gnu::noinline]] task<bool> count_copies(volumes_there& out_there, std::uint64_t first,
                                            std::uint64_t count);
  [[gnu::noinline]] task<bool> another_begins(window_type& on);
  [[gnu::noinline]] task<bool> find_other_owner();

  // erase_impl.hpp
  enum class takes : std::uint8_t { volume, partition, disk };
  // One call that erases: what it was told, and what its steps found. The public call names the
  // steps that are its own, so that a program links those of the calls that it makes and no others.
  struct erasure {
    takes what = takes::volume;
    task<cause> (basic_drive::*choose)(erasure&) = nullptr; // every call has one
    task<cause> (basic_drive::*is_free)(erasure&, std::span<std::byte>) = nullptr; // takes::volume
    look_options look{};
    const partition_there* shown = nullptr; // for takes::partition
    bool has_empty_gpt = false; // choose_volume() took a disk that has a GPT and no partition
    bool stopped = false;       // look.stop was requested in time
  };
  [[gnu::noinline]] task<bool> erase(typename System::format_options how, erasure now);
  [[gnu::noinline]] task<cause> make_volume(typename System::format_options how, erasure& now);
  [[gnu::noinline]] task<cause> choose_volume(erasure& now);
  [[gnu::noinline]] task<cause> choose_shown(erasure& now);
  [[gnu::noinline]] task<cause> choose_disk(erasure& now);
  [[gnu::noinline]] task<cause> find_room(erasure& now);
  [[gnu::noinline]] task<cause> find_partition(partition_there& there);
  [[gnu::noinline]] task<cause> fits_block_size(const partition::partition_info& part);
  [[gnu::noinline]] task<cause> what_it_holds(partition_there& there, io::cancel_token stop);
  [[gnu::noinline]] task<cause> make_format(typename System::format_options how, erasure& now,
                                            std::span<std::byte> memory);
  [[gnu::noinline]] task<cause> is_free(erasure& now, std::span<std::byte> memory);
  [[gnu::noinline]] task<cause> look_through(partition::contents first, erasure& now,
                                             std::span<std::byte> memory);
  static cause met_data(const look_options& look, std::uint64_t bytes) noexcept {
    if (look.out_found != nullptr)
      look.out_found->emplace(bytes);
    return error::may_hold_files;
  }
  partition::contents first_block_says() noexcept {
    const io::block_geometry shape = window_.geometry();
    return partition::first_block_says(sectors().first(shape.block_size), shape.block_count);
  }

  // files_impl.hpp
  [[gnu::noinline]] task<cause> sync_first();
  // Makes one change safe: `once()` gives the task of one try, which goes on from what the tries
  // before it have left on the volume.
  template <class Once>
  [[gnu::noinline]] task<cause> change(Once once);
  [[gnu::noinline]] task<cause> append_once(std::string_view path, std::span<const std::byte> bytes,
                                            std::optional<std::uint64_t>& old_size);
  [[gnu::noinline]] task<step_result<bool>>
  goes_on_with(typename System::file& file, std::uint64_t at, std::span<const std::byte> bytes);
  [[gnu::noinline]] task<cause> make_directory_once(std::string_view path);
  [[gnu::noinline]] task<cause> remove_once(std::string_view path, bool& out_there);
  [[gnu::noinline]] task<cause> replace(std::string_view path, std::span<const std::byte> bytes,
                                        std::uint32_t checksum);
  [[gnu::noinline]] task<cause> tidy(std::string_view path, bool& there);
  [[gnu::noinline]] task<cause> write(typename System::file& file, std::uint64_t at,
                                      std::span<const std::byte> bytes);
  [[gnu::noinline]] task<step_result<typename System::file>> open_file(std::string_view path,
                                                                       bool write = false);
  // `empty`: also cuts one that is there to no bytes.
  [[gnu::noinline]] task<step_result<typename System::file>> open_or_make(std::string_view path,
                                                                          bool empty = false);
  [[gnu::noinline]] task<cause> make_file(std::string_view path)
    requires requires(volume_type& volume) { volume.create(path); };
  [[gnu::noinline]] task<cause> cut(typename System::file& file, std::uint64_t size);
  [[gnu::noinline]] task<cause> remove_file(std::string_view path);
  [[gnu::noinline]] task<cause> rename_file(std::string_view from, std::string_view to);
  [[gnu::noinline]] task<step_result<std::optional<std::size_t>>>
  load_from(std::string_view path, std::span<std::byte> memory);
  [[gnu::noinline]] task<step_result<std::optional<std::size_t>>>
  read_from(std::string_view path, std::uint64_t at, std::span<std::byte> memory);
  [[gnu::noinline]] task<step_result<std::size_t>>
  read_bytes(typename System::file& file, std::uint64_t at, std::span<std::byte> memory);
  // Where the bytes of the file at `path` are: there, or in a whole file beside it of `most` bytes
  // at most; empty when there is none.
  [[gnu::noinline]] task<step_result<std::string_view>> whole_file(std::string_view path,
                                                                   std::size_t most);
  [[gnu::noinline]] task<cause> list_into(std::string_view path, std::size_t at_most, listing& out);
  [[gnu::noinline]] task<step_result<std::optional<typename System::file>>>
  open_directory(std::string_view path);
  [[gnu::noinline]] task<step_result<std::uint64_t>> count_free();
  [[gnu::noinline]] task<step_result<std::optional<std::uint64_t>>>
  size_of(std::string_view path, bool* out_protected = nullptr);
  [[gnu::noinline]] task<step_result<bool>> is_there(std::string_view path);
  [[gnu::noinline]] task<step_result<std::optional<std::uint32_t>>>
  find_beside(std::string_view path, unsigned number);
  [[gnu::noinline]] task<step_result<bool>> is_whole(step_result<typename System::file> file,
                                                     std::uint32_t checksum);
  [[gnu::noinline]] task<bool> is_left_by_keep(const typename System::entry_info& one);
  std::string_view name_beside(std::string_view path, std::uint32_t checksum) const noexcept;

  window_type window_;
  turns turns_;
  std::string_view ours_;         // options::ours
  std::u16string_view partition_; // options::partition
  [[no_unique_address]] detail::dated_by<Clock> time_;
  [[no_unique_address]] detail::medium_seen<D> seen_;
  detail::page_memory memory_; // while open, or while the device may write to it
  std::optional<report_type> report_;
  task<cause> (basic_drive::*held_)(bool) = nullptr; // begin_held(), once open() was called
  bool open_ = false;
  bool lent_ = false;  // volume() was called since the drive was opened
  bool asked_ = false; // would_go_on() has found the medium in its place, and no call ran since
  // find_volume() took a volume, and another partition may hold one whose first block is damaged.
  bool beside_damaged_ = false;
  bool for_files_ = false; // and the partition that it took has a type for files
  // A call that changes files did not come to its end, for a refused frame: on a drive that
  // stays open, clusters may be lost, or a file have two names, until settle() has run.
  bool broken_off_ = false;
  bool by_person_ = false;    // the call that runs is a repair that a person asked for
  bool only_to_read_ = false; // open() could not repair the volume, and opened it so
  bool read_copy_ = false;    // reads_copy() of the volume that was open last, or was refused
  // The call that runs, or that opened the drive, reads by copies: how. drop() ends it.
  const copy_reader* by_copies_ = nullptr; // &the_copies, or none
  const writer* writer_ = nullptr;         // &to_write, once a call wrote
  // What the medium that seen_ names may have lost of the volume unsafe_of_ (System::number_of):
  // look_at_medium().
  std::array<std::uint64_t, most_unsafe> unsafe_{};
  std::size_t unsafe_count_ = 0;
  std::uint32_t unsafe_of_ = 0;
  // How many calls have ended with a repair that nobody asked for and that failed, or was left out,
  // since one that did not (it may wrap), of which volume (System::number_of), and how the last
  // repair failed.
  bool repair_failed_ = false; // in the call that runs
  std::uint8_t repair_failures_ = 0;
  std::uint32_t failing_volume_ = 0;
  cause last_failure_;
};

} // namespace vtr::drive

#include <vtr/drive/detail/copies_impl.hpp> // IWYU pragma: export
#include <vtr/drive/detail/erase_impl.hpp>  // IWYU pragma: export
#include <vtr/drive/detail/files_impl.hpp>  // IWYU pragma: export
#include <vtr/drive/detail/open_impl.hpp>   // IWYU pragma: export
