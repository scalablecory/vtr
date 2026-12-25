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
// Every failure is thrown. The kinds go with the codes (drive::error, the volume's error, and
// partition::error, each with a text for a person in what()):
//  - io_failure: the device failed (io::raise_block_failure), the volume's `io` and
//    `writes_lost`, and no_medium;
//  - state_conflict: nothing_known, no_such_partition, needs_repair, closed; the volume's
//    not_found, exists, read_only;
//  - malformed_data: lost_table, first_copy_damaged, changed; a damaged table or volume;
//  - out_of_space: a full volume, and errc::no_buffer_space without memory for opening it;
//  - invalid_argument: the others, among them a disk that holds something else.
// What the device throws in find_medium(), and out_of_space for a refused coroutine frame,
// pass through. A drive that the call had opened is closed then, without a write.
//
// One call at a time: a second one while the first runs panics. A call cannot be canceled. The
// path, the bytes and the memory that a call was given stay as they are until it returns.
//
// Memory: while it is open, from alloc::pages: the file system's sectors and a page. A repair
// takes its bitmap for as long as it runs. Without the memory a call throws, and has written
// nothing. The memory goes back at the end, except after a device shut down: it may write to its
// last buffers still (`closed`; usb/host.hpp), so they are never used again, nor given back.
//
// The bodies are in detail/open_impl.hpp and detail/files_impl.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/drive/detail/cause.hpp>
#include <vtr/drive/detail/page_memory.hpp>
#include <vtr/drive/detail/window.hpp>
#include <vtr/drive/error.hpp> // IWYU pragma: export
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::drive {

// What a drive is told about the card that it wants. The texts outlive the drive.
struct options {
  // A file in the first directory that shows that a card is this program's. A volume on which
  // a write was broken off is repaired without a question when this file is there. **Its name is
  // all that tells whose the card is: take one that no other program gives a file.** Empty: a
  // person has to say repair().
  std::string_view ours{};
  // The name of the partition, as the table has it (u"data"; a GPT, since an MBR has no names).
  // Empty: the only one that holds this file system.
  std::u16string_view partition{};
};

// How open() mounts the volume.
struct open_options {
  bool read_only = false; // writes nothing, not even that the volume is in use
};

// `System` is the file system: fat/drive.hpp has one, and says what each member is.
template <io::block_device D, class System>
class basic_drive {
  using window_type = detail::window<D>;
  using volume_error = typename System::error;
  using cause = detail::cause<volume_error>;
  template <class T>
  using step_result = detail::step_result<T, volume_error>;

public:
  using volume_type = typename System::template volume<window_type>;
  using report_type = typename System::repair_report;

  // `device` outlives it. Nothing is asked of the device before the first call.
  explicit basic_drive(D& device, options how = {}) noexcept : window_(device), how_(how) {}
  basic_drive(const basic_drive&) = delete;
  basic_drive& operator=(const basic_drive&) = delete;
  // As forget().
  ~basic_drive() {
    forget();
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
  // A volume on which a write was broken off is repaired if it is this program's
  // (options::ours); else it throws needs_repair, and nothing was written. A card on which the
  // first use of all was broken off can be left so: marked, and without the file.
  task<void> open(open_options how = {});

  // Unmounts the volume. When it throws, the drive is closed all the same, and what volume()'s
  // user wrote since the last sync() may be lost. Does nothing on a closed drive.
  task<void> close();

  // Ends the mount without a write, as when the card was pulled out; what was not synced is
  // lost. No call may be running (it panics). Does nothing on a closed drive.
  void forget() noexcept {
    VTR_ASSERT(!busy_);
    drop();
  }

  [[nodiscard]] bool is_open() const noexcept { return open_; }

  // Repairs the volume that is there, whosever it is: **for a person who has said that the card
  // is theirs.** It frees what no file has, cuts a file whose end is broken, and formats nothing.
  // A drive that is open for reading only throws the volume's read_only.
  task<void> repair();

  // What the last repair changed, also one that a call made by itself, and only once: nothing
  // when there was none since the last question.
  std::optional<report_type> last_repair() noexcept { return std::exchange(report_, std::nullopt); }

  // **Erases** the volume that open() would take, and makes a new, empty one there. When there is
  // none, the whole device is erased with all that is on it, partitions too; but not when two or
  // more partitions fit, or none has the name in options::partition. A table that cannot be read
  // counts as none: nobody knows its partitions. For a person who has said that the card may be
  // erased. It leaves the options::ours file on the new volume, empty.
  task<void> erase_and_format(typename System::format_options how = {});

  // --- files ---
  // A path is as the volume takes it: "/logs/today.txt". No directory is made.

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

  // Whether a volume is there with that file on it. False, too, for a disk that holds anything
  // else, or nothing; it throws when the device fails or no medium is in it. Reads only, on a
  // closed drive. To choose among sticks: usb/stick.hpp's `wanted`.
  task<bool> holds(std::string_view path);

  // The volume of an open drive, for all that these calls do not do. Good until close(),
  // forget(), or a call that throws a failure of the device. A call can mount it again after a
  // failed flush, or when the one before it had no memory: a file or a place in a directory
  // from before then says invalid_argument, and is to be opened anew.
  // Throws: `state_conflict` (closed) when the drive is not open.
  [[nodiscard]] volume_type& volume() {
    if (!open_)
      detail::raise_by_code(error::closed);
    return volume_;
  }

protected:
  volume_type volume_; // mounted on window_ while open_

private:
  // One public call. Left by an exception, it closes what it had opened.
  class call {
  public:
    explicit call(basic_drive& of) noexcept : of_(&of) {
      VTR_ASSERT(!of.busy_);
      of.busy_ = true;
      of.window_.forget_failure();
    }
    call(const call&) = delete;
    call& operator=(const call&) = delete;
    ~call() {
      of_->busy_ = false;
      if (opened && !done)
        of_->drop();
    }
    bool opened = false; // the drive was closed before
    bool done = false;   // nothing is left to clean up

  private:
    basic_drive* of_;
  };
  // How a volume that needs a repair is taken.
  enum class repairs : std::uint8_t { ours, any };

  static constexpr int tries = 5;                 // to get one change safe
  static constexpr std::size_t work_bytes = 4096; // after the volume's sectors:
  static constexpr std::size_t name_bytes = 1024; // the path of a file beside, then a buffer
  static constexpr std::size_t suffix_bytes = 13; // ".1A2B3C4D.new"
  // Files beside one name: keep() leaves one or two, whatever cuts it. More are `corrupt`, since
  // each costs a look through the directory, and a stranger's may be full of them.
  static constexpr unsigned most_beside = 8;
  static constexpr std::size_t page_bytes = 4096;         // where alloc::pages' memory begins
  static constexpr std::uint32_t most_at_once = 1u << 30; // of bytes in one lease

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
  static bool ends_mount(cause c) noexcept;
  static bool may_try_again(cause c) noexcept;
  static bool says_other_contents(cause c) noexcept;
  // Each has a frame of its own only while it runs: together they are far larger than what the
  // calls keep during their work.
  [[gnu::noinline]] task<cause> begin(call& now, bool read_only);
  [[gnu::noinline]] task<cause> end(call& now, cause so_far);
  [[gnu::noinline]] task<cause> open_volume(bool read_only, repairs which);
  [[gnu::noinline]] task<cause> mount(bool read_only);
  [[gnu::noinline]] task<cause> mount_again();
  [[gnu::noinline]] task<cause> settle();
  [[gnu::noinline]] task<cause> find_volume();
  [[gnu::noinline]] task<cause> find_medium();
  [[gnu::noinline]] task<step_result<bool>> begins_volume(const partition::partition_info& part);
  [[gnu::noinline]] task<cause> what_is_there();
  [[gnu::noinline]] task<cause> repair_volume();
  [[gnu::noinline]] task<cause> format_volume(typename System::format_options how);

  // files_impl.hpp
  [[gnu::noinline]] task<cause> sync_first();
  [[gnu::noinline]] task<cause> append_to(std::string_view path, std::span<const std::byte> bytes);
  [[gnu::noinline]] task<cause> append_once(std::string_view path, std::span<const std::byte> bytes,
                                            std::optional<std::uint64_t>& old_size);
  [[gnu::noinline]] task<cause> keep_as(std::string_view path, std::span<const std::byte> bytes);
  [[gnu::noinline]] task<cause> replace(std::string_view path, std::span<const std::byte> bytes,
                                        std::uint32_t checksum);
  [[gnu::noinline]] task<cause> tidy(std::string_view path, bool& there);
  [[gnu::noinline]] task<cause> write(typename System::file& file, std::uint64_t at,
                                      std::span<const std::byte> bytes);
  [[gnu::noinline]] task<step_result<typename System::file>>
  open_file(std::string_view path, typename System::open_mode how);
  [[gnu::noinline]] task<cause> make_file(std::string_view path);
  task<step_result<typename System::file>> open_or_make(std::string_view path,
                                                        typename System::open_mode how = {});
  [[gnu::noinline]] task<cause> remove_file(std::string_view path);
  [[gnu::noinline]] task<cause> rename_file(std::string_view from, std::string_view to);
  [[gnu::noinline]] task<step_result<std::optional<std::size_t>>>
  load_from(std::string_view path, std::span<std::byte> memory);
  [[gnu::noinline]] task<step_result<std::optional<std::uint64_t>>> size_of(std::string_view path);
  [[gnu::noinline]] task<step_result<bool>> is_there(std::string_view path);
  [[gnu::noinline]] task<step_result<std::optional<std::uint32_t>>>
  find_beside(std::string_view path, unsigned number);
  [[gnu::noinline]] task<step_result<bool>> is_whole(std::string_view beside,
                                                     std::uint32_t checksum);
  std::string_view name_beside(std::string_view path, std::uint32_t checksum) const noexcept;

  window_type window_;
  options how_;
  detail::page_memory memory_; // while open, or while the device may write to it
  std::optional<report_type> report_;
  bool open_ = false;
  bool busy_ = false; // a call runs
  // A call that changes files did not come to its end, for a refused frame: on a drive that
  // stays open, clusters may be lost, or a file have two names, until settle() has run.
  bool broken_off_ = false;
};

} // namespace vtr::drive

#include <vtr/drive/detail/files_impl.hpp> // IWYU pragma: export
#include <vtr/drive/detail/open_impl.hpp>  // IWYU pragma: export
