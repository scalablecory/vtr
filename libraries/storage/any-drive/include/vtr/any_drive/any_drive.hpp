// A card, a stick or a disk with a volume on it, FAT or exFAT, for a program that keeps files there
// and takes what somebody puts in. What each call does, and what it throws, is in
// <vtr/drive/drive.hpp>; here is what comes on top.
//
//   vtr::any_drive drive(card, clock, {.ours = "/orchard-gate.csv"});
//   co_await drive.append("/orchard-gate.csv", "06:10,open\n");
//
// Each call on a drive that is not open looks which of the two is there, and gives itself to that
// one's drive (`fat::drive`, `exfat::drive`). On a disk that has one of each, that is the one with
// the options::ours file; when neither has it, or both, the call throws which_partition. When none
// is there, it throws what `fat::drive` says of the disk.
//
// The codes of a volume's failures are of its own file system: `e.is(vtr::fat::error::no_space)` is
// not true of a full exFAT card. `e.code()` is common to both.
//
// There is no volume() here. A program that wants one takes the drive of that file system.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/drive/drive.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr {

// What a repair changed, in words for both file systems. 0 in `files_cut` does not prove that no
// line is missing (drive's README, "Known hazards").
struct any_repair {
  std::uint32_t files_cut = 0;      // files whose end may be missing
  std::uint32_t files_unsure = 0;   // files that may have bytes that are not theirs
  std::uint32_t removed = 0;        // files and directories that could not be saved
  std::uint32_t clusters_freed = 0; // pieces of the volume that no file had
};

// How any_drive makes a new volume.
struct any_format {
  const char* label = ""; // what a PC shows; up to 11 characters, capitals for FAT; none
};

// What open_from_copies() says of the volume that it chose.
struct any_opened {
  // The disk has a damaged volume of the other kind, which may have the options::ours file too, and
  // a newer one: tell the person. `fat::drive` or `exfat::drive` opens that one.
  bool other_may_have_ours = false;
};

// See the header comment.
template <io::block_device D, class Clock = drive::no_clock>
class any_drive {
public:
  // `device`, `clock` and the texts in `how` outlive it. Nothing is asked of the device before the
  // first call.
  explicit any_drive(D& device, drive::options how = {}) noexcept
    requires std::same_as<Clock, drive::no_clock>
      : device_(&device), fat_(device, how), exfat_(device, how), ours_(how.ours) {}
  any_drive(D& device, Clock& clock, drive::options how = {}) noexcept
    requires drive::clock<Clock>
      : device_(&device), fat_(device, clock, how), exfat_(device, clock, how), ours_(how.ours) {}
  any_drive(const any_drive&) = delete;
  any_drive& operator=(const any_drive&) = delete;
  // As forget(). No call may run or wait, changed() included (it panics).
  ~any_drive() {
    if (!turns_.idle())
      vtr::panic("an any_drive was destroyed while a call on it runs or waits");
  }

  // --- the medium ---

  task<void> open(drive::open_options how = {});
  // Only for a person who wants to save what is left on a failing card: to be read only, also what
  // an old copy says. **A file's bytes can be another's then** (drive.hpp). When the disk has one
  // of each kind and a lost sector hides whether one of them has the options::ours file, it takes
  // the other when that has it, and says so; else it takes the damaged one.
  task<any_opened> open_from_copies();
  task<void> close();
  // No call may be running (it panics).
  void forget() noexcept {
    if (turns_.taken())
      vtr::panic("any_drive::forget() while a call runs");
    fat_.forget();
    exfat_.forget();
  }
  [[nodiscard]] bool is_open() const noexcept { return fat_.is_open() || exfat_.is_open(); }

  // Waits until a card is put in, and tells each one once.
  task<bool> changed(io::cancel_token stop);
  // Waits for the turn of the next call, and may be asked to stop meanwhile.
  [[nodiscard]] drive::turns::awaiter turn(io::cancel_token stop) noexcept {
    return turns_.wait(stop);
  }

  // Only when a person has said that the card is theirs.
  task<void> repair();
  // The same for a card that is open by open_from_copies(). A card that cannot read its first block
  // any more neither of them writes: every call but open_from_copies() throws
  // drive::error::first_block_lost, for the card may be somebody else's by now (drive.hpp).
  task<void> repair_from_copies();
  // Whether the last call has met a block that is lost and has such a copy.
  [[nodiscard]] bool reads_copy() const noexcept {
    return fat_.reads_copy() || exfat_.reads_copy();
  }
  // What the last repair changed; nothing when there was none since the last question.
  std::optional<any_repair> last_repair() noexcept;
  // Only when a person has said that the card may be erased. **Erases a blank medium, or a disk or
  // card whose one partition for files is FAT, exFAT or NTFS, with everything on it**, a disk of a
  // Windows computer in a USB adapter too, and the start-up partition of a Raspberry Pi's card;
  // everything else it refuses (drive.hpp). To ask first which one it is, begin with
  // partition_to_erase(). The new volume is of the old one's kind; without an old one it is FAT up
  // to 32 GB, and exFAT above, as PCs expect.
  task<void> erase_and_format(any_format how = {});
  // False, and nothing is written, when `look.stop` was requested before the first write: it can
  // take seconds until it is sure that a medium is blank.
  task<bool> erase_and_format(any_format how, drive::look_options look);
  // The partition that options::partition names, or the only one, for the person who is asked; and
  // then **erases** just that one, whatever is in it. The new volume is of the old one's kind, and
  // else FAT up to 32 GB, and exFAT above.
  task<drive::partition_there> partition_to_erase(io::cancel_token stop = {});
  task<void> erase_partition(drive::partition_there shown, any_format how = {});
  // Only when a person has said that all of the disk may go, its partitions too. The new volume is
  // FAT up to 32 GB, and exFAT above.
  task<void> erase_whole_disk(any_format how = {});
  task<std::uint64_t> free_bytes();

  // For a drive without a clock: the date that files get from now on. False, and nothing changes,
  // for a time that a card cannot have.
  bool set_time(const drive::date_time& now) noexcept
    requires std::same_as<Clock, drive::no_clock>;

  // --- files ---

  task<void> append(std::string_view path, std::span<const std::byte> bytes);
  task<void> append(std::string_view path, std::string_view text) {
    return append(path, std::as_bytes(std::span(text)));
  }
  task<void> keep(std::string_view path, std::span<const std::byte> bytes);
  task<void> keep(std::string_view path, std::string_view text) {
    return keep(path, std::as_bytes(std::span(text)));
  }
  task<std::optional<std::span<std::byte>>> load(std::string_view path,
                                                 std::span<std::byte> memory);
  task<std::optional<std::string_view>> load(std::string_view path, std::span<char> memory);
  task<std::optional<std::span<std::byte>>> read(std::string_view path, std::uint64_t at,
                                                 std::span<std::byte> memory);
  task<std::optional<std::string_view>> read(std::string_view path, std::uint64_t at,
                                             std::span<char> memory);
  task<drive::listing> list(std::string_view path, drive::list_options how = {});
  task<void> make_directory(std::string_view path);
  task<bool> remove(std::string_view path);
  // Also when only one of two volumes has it.
  task<bool> holds(std::string_view path);

private:
  using fat_drive = fat::drive<D, fat::all_letters, Clock>;
  using exfat_drive = exfat::drive<D, Clock>;
  enum class kind : std::uint8_t { fat, exfat };

  // The turn of one call.
  class call {
  public:
    explicit call(drive::turns& of) noexcept : of_(&of) { of.take(); }
    call(const call&) = delete;
    call& operator=(const call&) = delete;
    ~call() { of_->leave(); }

  private:
    drive::turns* of_;
  };

  // Which drive is open on the medium that is there, if one is; asks the device. For a call that
  // `goes_on` with the medium that was open, the open one also when another is there: it refuses.
  [[gnu::noinline]] task<std::optional<kind>> held(bool goes_on);
  [[nodiscard]] bool only_reads() const noexcept {
    return fat_.only_reads() || exfat_.only_reads();
  }
  template <class Repair>
  [[gnu::noinline]] task<void> repair_with(Repair repair);
  // Which of the two the medium is for. The drives are closed.
  [[gnu::noinline]] task<kind> look();
  // Whether another one could be meant than the volume that would be taken: there is one of each
  // kind, or a damaged one.
  static bool is_unsure(const drive::volumes_there& there) noexcept {
    return (there.own != 0 && (there.other != 0 || there.damaged != 0)) ||
           (there.other != 0 && there.damaged != 0);
  }
  // Then: the one with the program's file.
  [[gnu::noinline]] task<kind> choose_ours();
  // The same for open_from_copies(), where a volume may have lost the sector that would tell: the
  // one that has the file, or else the only one that may have it. `out_unsure`: the first of these,
  // and the other one may have the file too.
  [[gnu::noinline]] task<kind> choose_damaged(bool& out_unsure);
  // Whether the drive's volume has the program's file, or nothing when that is lost. Closes it.
  template <class Drive>
  [[gnu::noinline]] task<std::optional<bool>> has_ours(Drive& on);
  // For a call: a drive that was held open on another medium is open again, on this one.
  [[gnu::noinline]] task<kind> pick(bool goes_on);
  // Which one to format.
  [[gnu::noinline]] task<kind> pick_for_format(bool whole);
  // What one of the calls that erase takes: `shown`, or the whole disk, or the volume.
  struct erasure {
    drive::look_options look{};
    const drive::partition_there* shown = nullptr;
    bool whole = false;
  };
  // False when it was stopped before the first write.
  [[gnu::noinline]] task<bool> make_volume(any_format how, erasure what);
  template <class Drive, class Options>
  static task<bool> erase_with(Drive& on, Options options, erasure what);

  // One call: `work` takes either drive, and gives its task.
  template <class Work>
  auto with(Work work, bool goes_on = false) -> decltype(work(std::declval<fat_drive&>()));

  static constexpr std::uint64_t most_for_fat = std::uint64_t{32} << 30; // bytes

  D* device_;
  fat_drive fat_; // at most one of the two is open
  exfat_drive exfat_;
  drive::turns turns_;
  std::string_view ours_; // options::ours
};

template <class D>
any_drive(D&) -> any_drive<D>;
template <class D>
any_drive(D&, drive::options) -> any_drive<D>;
template <class D, drive::clock C>
any_drive(D&, C&) -> any_drive<D, C>;
template <class D, drive::clock C>
any_drive(D&, C&, drive::options) -> any_drive<D, C>;

} // namespace vtr

#include <vtr/any_drive/detail/any_drive_impl.hpp> // IWYU pragma: export
