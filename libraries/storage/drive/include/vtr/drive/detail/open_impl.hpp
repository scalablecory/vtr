// How a drive finds, mounts, repairs, makes and leaves its volume. The declarations and
// contracts are in `../drive.hpp`, which includes this file at its end.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/drive/drive.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::drive {

namespace detail {

// The partition that a PC starts from: it belongs to the PC, whatever file system it has.
constexpr bool starts_a_pc(const partition::partition_info& part) noexcept {
  return part.mbr_type == 0xef || part.type == partition::type_guid::efi_system;
}

// Whether the table gives it a type under which PCs and cameras keep files. Linux's own is not
// among them: a board's card has such a partition beside the one with the files.
constexpr bool is_for_files(const partition::partition_info& part) noexcept {
  switch (part.mbr_type) {
  case 0x01: // FAT12
  case 0x04: // FAT16
  case 0x06:
  case 0x07: // exFAT and NTFS
  case 0x0b: // FAT32
  case 0x0c:
  case 0x0e: // FAT16
    return true;
  default:
    return part.type == partition::type_guid::basic_data;
  }
}

constexpr bool has_name(const partition::partition_info& part, std::u16string_view name) noexcept {
  const std::u16string_view all(part.name.data(), part.name.size());
  return all.substr(0, all.find(u'\0')) == name;
}

constexpr error not_ours(partition::contents what) noexcept {
  switch (what) {
  case partition::contents::table:
    return error::other_partitions;
  case partition::contents::empty_table:
    return error::empty_table;
  case partition::contents::lost_table:
    return error::lost_table;
  case partition::contents::fat:
    return error::other_fat;
  case partition::contents::exfat:
    return error::other_exfat;
  case partition::contents::ntfs:
    return error::other_ntfs;
  case partition::contents::nothing_known:
    return error::nothing_known;
  case partition::contents::something_else:
    break;
  }
  return error::other_contents;
}

} // namespace detail

// --- the public calls ---

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::open(open_options how) {
  co_await turns_.wait();
  call now(*this);
  cause failed;
  if (open_)
    failed = co_await same_medium();
  if (open_ && (failed || (volume_.read_only() && !how.read_only)))
    drop(); // the medium was away, or nothing was written
  failed = cause{};
  held_ = &basic_drive::begin_held;
  if (!open_) {
    now.opened = true;
    failed = co_await open_volume(how.read_only, &basic_drive::repair_volume, repairs::ours);
  }
  now.done = true;
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::close() {
  co_await turns_.wait();
  call now(*this);
  if (!open_)
    co_return;
  now.opened = true; // closed also when a frame is refused
  cause failed = co_await same_medium();
  if (failed == cause(error::was_away) && !lent_)
    co_return; // nothing waited to be written, and `now` closes the drive
  if (!failed)
    failed = co_await settle();
  if (!failed) {
    const auto closed = co_await volume_.unmount();
    if (!closed)
      failed = why(closed.error());
  }
  drop();
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::repair() {
  co_await turns_.wait();
  call now(*this);
  cause failed;
  bool repaired = false;
  const bool stays = open_;
  if (open_ && volume_.read_only()) {
    failed = volume_error::read_only; // on the next medium too
  } else if (open_) {
    failed = co_await same_medium();
    if (failed)
      drop();
    failed = cause{};
  }
  if (!open_) {
    now.opened = true;
    report_.reset(); // of an earlier call
    failed = co_await open_volume(false, &basic_drive::repair_volume, repairs::any);
    repaired = report_.has_value();
    now.opened = !stays;
  }
  // Also a volume that needs none: a person asked for it.
  if (!failed && !repaired)
    failed = co_await repair_volume();
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_and_format(typename System::format_options how) {
  co_await turns_.wait();
  call now(*this);
  now.opened = !open_;
  drop();
  cause failed = co_await format_volume(how, false);
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_whole_disk(typename System::format_options how) {
  co_await turns_.wait();
  call now(*this);
  now.opened = !open_;
  drop();
  cause failed = co_await format_volume(how, true);
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::would_go_on() {
  co_await turns_.wait();
  call now(*this);
  asked_ = false;
  if (!open_)
    co_return true;
  if (lent_)
    co_return false; // the call says so
  const cause failed = co_await same_medium();
  asked_ = !failed;
  co_return failed == cause(error::was_away);
}

template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::changed(io::cancel_token stop) {
  static_assert(detail::tells_of_medium<D>,
                "this device cannot tell that a card was put in: a drive finds the card that is "
                "there at each call, so call it when a card is wanted");
  const typename detail::medium_seen<D>::waiter waits(seen_);
  co_return co_await detail::next_medium(window_.device(), seen_.told, stop);
}

// --- one call ---

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::begin(call& now, mender mends, bool goes_on) -> task<cause> {
  if (open_) {
    // In two steps: GCC fails on an await of a call through a pointer to a member.
    task<cause> looking = (this->*held_)(goes_on);
    co_return co_await std::move(looking);
  }
  now.opened = true;
  co_return co_await open_volume(mends == nullptr, mends, repairs::ours);
}

// begin() on a drive that open() has opened.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::begin_held(bool goes_on) -> task<cause> {
  const cause failed = co_await same_medium();
  if (!failed)
    co_return co_await settle();
  if (failed != cause(error::was_away) || lent_ || goes_on)
    co_return failed;
  // Nothing was done yet, and nothing is lost.
  co_return co_await open_next();
}

// Whether the medium is still the one that the volume was mounted from, and was not away since:
// else nothing that was read before is true any more. It costs a request only on a device that
// has_to_be_asked(), and after a request that failed: a wire that is tied to ground says nothing.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::same_medium() -> task<cause> {
  if (std::exchange(asked_, false))
    co_return cause{};
  if constexpr (detail::tells_of_medium<D> || detail::counts_medium<D>) {
    if (detail::has_to_be_asked(window_.device()) ||
        (detail::counts_medium<D> && window_.failure())) {
      const std::uint32_t size = window_.geometry().block_size;
      for (int left = tries;;) {
        window_.forget_failure();
        const auto got = co_await window_.read_blocks(0, 1, vtr::lease::borrow(work().first(size)));
        if (got.status)
          break;
        if (detail::medium_is_gone(got.status.error()) || --left == 0)
          co_return device_failure(got.status.error());
      }
    }
    const auto number = detail::medium_number(window_.device());
    if (number != seen_.opened_on)
      co_return number == 0 ? error::no_medium : error::was_away;
  }
  window_.forget_failure();
  co_return cause{};
}

// Another medium is there than the one that the drive is held open on.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::open_next() -> task<cause> {
  const bool read_only = volume_.read_only();
  drop();
  co_return co_await open_volume(read_only, &basic_drive::repair_volume, repairs::ours);
}

// Repairs what a change of this program left on an open drive when it was broken off.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::settle() -> task<cause> {
  if (!volume_.needs_repair()) {
    if (!broken_off_)
      co_return cause{};
    // The program may have written more since then.
    if (const cause failed = co_await sync_first())
      co_return failed;
  }
  const cause failed = co_await mount_again();
  if (!failed)
    broken_off_ = false;
  co_return failed;
}

// Takes a call to its end, whose work ended with `so_far`, and gives what is to be thrown.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::end(call& now, cause so_far) -> task<cause> {
  if (ends_mount(so_far)) {
    drop();
  } else if (now.opened && open_) {
    // What the call had to do is done and safe: to throw when the volume cannot be unmounted
    // would have the program do it twice. The next call finds the volume marked.
    (void)co_await volume_.unmount();
    drop();
  }
  now.done = true;
  broken_off_ = false;
  co_return so_far;
}

// The same for a call that only reads: a volume that it opened itself has nothing to be written.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::end_reading(call& now, cause so_far) noexcept -> cause {
  if (ends_mount(so_far) || now.opened)
    drop();
  now.done = true;
  broken_off_ = false;
  return so_far;
}

template <io::block_device D, class System, class Clock>
void basic_drive<D, System, Clock>::drop() noexcept {
  volume_.abandon();
  open_ = lent_ = asked_ = broken_off_ = false;
  window_.forget_failure();
  if (!window_.may_hold_memory())
    memory_.release();
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::why(volume_error failed) const noexcept -> cause {
  if ((failed == volume_error::io || failed == volume_error::writes_lost) && window_.failure() &&
      detail::medium_is_gone(*window_.failure()))
    return error::no_medium;
  return failed;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::device_failure(errc code) const noexcept -> cause {
  return detail::medium_is_gone(code) ? cause(error::no_medium) : cause(code);
}

// Whether the volume cannot be used any more after a call that failed so.
template <io::block_device D, class System, class Clock>
bool basic_drive<D, System, Clock>::ends_mount(cause c) noexcept {
  return c.from == cause::origin::device || c == cause(error::no_medium) ||
         c == cause(error::was_away) || c == cause(error::changed) || may_try_again(c);
}

template <io::block_device D, class System, class Clock>
bool basic_drive<D, System, Clock>::may_try_again(cause c) noexcept {
  return c == cause(volume_error::io) || c == cause(volume_error::writes_lost);
}

// Whether opening failed for what is on the medium, and not for the device or the memory.
template <io::block_device D, class System, class Clock>
bool basic_drive<D, System, Clock>::says_other_contents(cause c) noexcept {
  switch (c.from) {
  case cause::origin::drive:
    return c != cause(error::no_medium) && c != cause(error::was_away) &&
           c != cause(error::unsuitable_alignment);
  case cause::origin::table:
    return true; // table_failure() has made a device's failure of the table's `io`
  case cause::origin::volume:
    return !may_try_again(c);
  case cause::origin::none:
  case cause::origin::memory:
  case cause::origin::device:
    break;
  }
  return false;
}

// --- finding the volume ---

template <io::block_device D, class System, class Clock>
bool basic_drive<D, System, Clock>::take_memory(std::uint32_t block_size) {
  const std::size_t wanted = System::memory(block_size) + work_bytes;
  // What a device that shut down may write to still is not used again, for this device or the next.
  if (window_.used_memory() || (window_.may_hold_memory() && memory_.bytes().size() < wanted)) {
    memory_.leak();
    window_.new_memory();
  }
  if (memory_.bytes().size() < wanted)
    memory_ = detail::page_memory(wanted);
  return !memory_.bytes().empty();
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::open_volume(bool read_only, mender mends, repairs which)
    -> task<cause> {
  cause failed = co_await find_volume();
  if (!failed && beside_damaged_)
    failed = co_await is_shown_ours();
  if (!failed)
    failed = co_await mount(read_only);
  if (!failed && mends != nullptr && volume_.needs_repair()) { // one mounted to read never does
    if (which == repairs::ours) {
      auto ours = step_result<bool>(false);
      if (!ours_.empty())
        ours = co_await is_there(ours_);
      if (!ours)
        failed = ours.error();
      else if (!*ours)
        failed = error::needs_repair;
    }
    if (!failed) {
      task<cause> mending = (this->*mends)(); // in two steps, as in begin()
      failed = co_await std::move(mending);
    }
  }
  if (failed)
    drop();
  co_return failed;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::mount(bool read_only) -> task<cause> {
  // First, so that a medium that goes away meanwhile is another one.
  seen_.opened(window_.device());
  auto mounting = System::mount(volume_, window_, sectors(), read_only);
  const auto mounted = co_await std::move(mounting);
  open_ = mounted.has_value();
  if (open_)
    co_return cause{};
  if (mounted.error() == System::no_volume && window_.has_all())
    co_return co_await what_is_there();
  co_return why(mounted.error());
}

// The same volume, which this program has written to, so its repair is not another's. After the
// medium was away it may be anybody's, and nothing is written.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::mount_again() -> task<cause> {
  volume_.abandon();
  open_ = false;
  cause failed = co_await same_medium();
  if (!failed)
    failed = co_await mount(false);
  if (!failed && volume_.needs_repair())
    failed = co_await repair_volume();
  co_return failed;
}

// Whether the options and the partition's type leave it as one that could be meant.
template <io::block_device D, class System, class Clock>
bool basic_drive<D, System, Clock>::may_be_meant(
    const partition::partition_info& part) const noexcept {
  return partition_.empty() ? !detail::starts_a_pc(part) : detail::has_name(part, partition_);
}

// Chooses the blocks and takes the memory. For look(), with another `System`, it chooses none, and
// counts the volumes in `out_there`.
template <io::block_device D, class System, class Clock>
template <class Other>
auto basic_drive<D, System, Clock>::find_volume(volumes_there* out_there) -> task<cause> {
  std::expected<partition::table<>, partition::error> found;
  for (bool looked = false;;) {
    window_.take_all();
    const io::block_geometry shape = window_.geometry();
    if (shape.block_count != 0) {
      if (shape.buffer_alignment > page_bytes)
        co_return error::unsuitable_alignment;
      if (!take_memory(shape.block_size))
        co_return cause::no_memory();
      vtr::lease block = vtr::lease::borrow(sectors());
      auto reading = partition::read_table(window_, block);
      found = co_await std::move(reading);
      if (found || found.error() != partition::error::io)
        break;
    }
    if (looked) {
      const errc code = window_.failure() ? *window_.failure() : errc::not_connected;
      co_return device_failure(code);
    }
    looked = true;
    if (const cause failed = co_await find_medium())
      co_return failed;
  }
  if constexpr (!std::is_void_v<Other>) // also without a table: a new volume takes the disk then
    out_there->bytes = window_.geometry().block_count * window_.geometry().block_size;
  if (!found)
    co_return found.error();
  if constexpr (!std::is_void_v<Other>) {
    auto counting = count_volumes<Other>(*found, *out_there);
    co_return co_await std::move(counting);
  }
  beside_damaged_ = false;
  if (found->k == partition::kind::none)
    co_return partition_.empty() ? cause{} : cause(error::no_such_partition);

  const partition::partition_info* chosen = nullptr;
  for (const partition::partition_info& part : found->partitions()) {
    if (!may_be_meant(part))
      continue;
    if (partition_.empty()) {
      if (const cause failed = co_await read_first_block(part.first))
        co_return failed;
      if (!System::begins_volume(first_block(), window_.geometry().block_size, part.count)) {
        const auto other = partition::volume_in(first_block());
        beside_damaged_ = beside_damaged_ ||
                          (detail::is_for_files(part) && (!other || *other == System::on_disk));
        continue;
      }
    }
    if (chosen != nullptr)
      co_return error::which_partition;
    chosen = &part;
  }
  if (found->dropped != 0 && (chosen != nullptr || partition_.empty()))
    co_return error::which_partition; // one that was not looked at could be meant too
  // After the choice, so that erase_and_format() knows of two that fit.
  if (found->k == partition::kind::gpt && !found->primary_ok)
    co_return error::first_copy_damaged;
  if (chosen == nullptr)
    co_return partition_.empty() ? error::other_partitions : error::no_such_partition;
  window_.take(chosen->first, chosen->count);
  co_return cause{};
}

// For a volume that find_volume() took beside a damaged one: which_partition, unless the program's
// file is on it. Writes nothing.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::is_shown_ours() -> task<cause> {
  if (ours_.empty())
    co_return error::which_partition;
  cause failed = co_await mount(true);
  if (!failed) {
    const auto ours = co_await is_there(ours_);
    if (!ours)
      failed = ours.error();
    else if (!*ours)
      failed = error::which_partition;
  }
  volume_.abandon();
  open_ = false;
  co_return says_other_contents(failed) ? cause(error::which_partition) : failed;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_medium() -> task<cause> {
  if constexpr (detail::finds_medium<D>) {
    auto finding = window_.device().find_medium(io::cancel_token{});
    const io::result<void> found = co_await std::move(finding);
    if (!found)
      co_return device_failure(found.error());
  }
  window_.forget_failure();
  co_return cause{};
}

// Reads the block to where first_block() is.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::read_first_block(std::uint64_t at) -> task<cause> {
  const auto got = co_await window_.read_blocks(at, 1, vtr::lease::borrow(sectors()));
  co_return got.status ? cause{} : device_failure(got.status.error());
}

// Counts the volumes of this file system and of `Other` among what could be meant.
template <io::block_device D, class System, class Clock>
template <class Other>
auto basic_drive<D, System, Clock>::count_volumes(const partition::table<>& found,
                                                  volumes_there& out_there) -> task<cause> {
  const io::block_geometry shape = window_.geometry();
  // Whether it is one of the two.
  const auto count = [&](std::uint64_t blocks) {
    const bool own = System::begins_volume(first_block(), shape.block_size, blocks);
    const bool other = Other::begins_volume(first_block(), shape.block_size, blocks);
    out_there.own += own;
    out_there.other += other;
    return own || other;
  };
  if (found.k == partition::kind::none) {
    if (!partition_.empty())
      co_return cause{};
    if (const cause failed = co_await read_first_block(0))
      co_return failed;
    count(shape.block_count);
    co_return cause{};
  }
  for (const partition::partition_info& part : found.partitions()) {
    if (!may_be_meant(part))
      continue;
    if (const cause failed = co_await read_first_block(part.first))
      co_return failed;
    if (!count(part.count) && detail::is_for_files(part) &&
        partition::volume_in(first_block()) != partition::contents::ntfs)
      ++out_there.damaged;
    // Only this one is formatted then: it has the name, or the type (find_room()).
    if (!partition_.empty() || detail::is_for_files(part))
      out_there.bytes = part.count * shape.block_size;
  }
  co_return cause{};
}

template <io::block_device D, class System, class Clock>
template <class Other>
task<volumes_there> basic_drive<D, System, Clock>::look() {
  co_await turns_.wait();
  call now(*this);
  now.opened = true; // for the memory, however it ends
  drop();
  volumes_there there;
  const cause failed = co_await find_volume<Other>(&there);
  if (failed && !says_other_contents(failed))
    detail::raise_cause(failed);
  co_return there;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::what_is_there() -> task<cause> {
  vtr::lease buffer = vtr::lease::borrow(sectors());
  auto looking = partition::identify(window_, buffer);
  const auto found = co_await std::move(looking);
  if (!found)
    co_return window_.failure() ? device_failure(*window_.failure()) : cause(found.error());
  // A start of a volume of this kind that cannot be one: damaged, or cut off.
  if (*found == System::on_disk)
    co_return cause(System::no_volume);
  co_return detail::not_ours(*found);
}

// --- repairing and making one ---

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::repair_volume() -> task<cause> {
  const std::size_t words = System::repair_words(volume_.geometry());
  const detail::page_memory memory(words * sizeof(std::uint64_t));
  if (memory.bytes().empty())
    co_return cause::no_memory();
  auto* const bits = new (memory.bytes().data()) std::uint64_t[words];
  report_type report{};
  auto repairing = System::repair(volume_, std::span(bits, words), report);
  const auto repaired = co_await std::move(repairing);
  if (!repaired)
    co_return why(repaired.error());
  report_ = report;
  co_return cause{};
}

// Where a new volume goes on a disk whose partitions hold none that open() would take: in the only
// one of a type for files. On a disk whose table is empty it is the whole disk.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_room() -> task<cause> {
  window_.take_all();
  vtr::lease block = vtr::lease::borrow(sectors());
  auto reading = partition::read_table(window_, block);
  const auto found = co_await std::move(reading);
  if (!found)
    co_return window_.failure() ? device_failure(*window_.failure()) : cause(found.error());
  // One of the old kind has an entry then, of a partition for others that nothing says a word of.
  if (found->partitions().empty())
    co_return found->k == partition::kind::gpt ? cause{} : cause(error::other_partitions);
  const partition::partition_info* only = nullptr;
  for (const partition::partition_info& part : found->partitions()) {
    if (!may_be_meant(part) || !detail::is_for_files(part))
      continue;
    if (only != nullptr)
      co_return error::which_partition;
    only = &part;
  }
  if (only == nullptr)
    co_return error::other_partitions;
  window_.take(only->first, only->count);
  co_return cause{};
}

// Whether nothing speaks against writing over a whole disk without a partition: may_hold_files when
// something does. A volume that begins in its first block may go, also one that a format which was
// cut short has left. It reads the places where most first partitions begin; what is only
// elsewhere, or is no FAT, exFAT or NTFS, is not seen behind a first block that is blank.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::is_free() -> task<cause> {
  if (const cause failed = co_await read_first_block(0))
    co_return failed;
  const io::block_geometry shape = window_.geometry();
  switch (partition::first_block_says(sectors().first(shape.block_size), shape.block_count)) {
  case partition::contents::fat:
  case partition::contents::exfat:
  case partition::contents::ntfs:
    co_return cause{};
  case partition::contents::lost_table:
  case partition::contents::something_else:
    co_return error::may_hold_files;
  case partition::contents::table: // a GPT without a partition, as find_room() says
  case partition::contents::empty_table:
  case partition::contents::nothing_known:
    break;
  }
  const cause there = co_await what_is_there();
  if (there == cause(error::lost_table) || !says_other_contents(there))
    co_return there;
  // At 1 MiB, also in blocks of 4096 bytes, at 4, 8 and 16 MiB, and where disks of 63 sectors a
  // track had it.
  for (const std::uint64_t start : {63, 256, 2048, 8192, 16384, 32768}) {
    if (start >= shape.block_count)
      break;
    if (const cause failed = co_await read_first_block(start))
      co_return failed;
    if (partition::volume_in(first_block()))
      co_return error::may_hold_files;
  }
  co_return cause{};
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::format_volume(typename System::format_options how, bool whole)
    -> task<cause> {
  cause unclear = co_await find_volume();
  if (whole) {
    if (!unclear || says_other_contents(unclear))
      unclear = partition_.empty() ? cause{} : cause(error::no_such_partition);
    window_.take_all();
  } else if (unclear == cause(error::other_partitions)) {
    unclear = co_await find_room();
  } else if (!unclear && beside_damaged_) {
    unclear = co_await is_shown_ours();
  }
  if (!whole && !unclear && window_.has_all())
    unclear = co_await is_free();
  if (unclear)
    co_return unclear;
  {
    // One write of a block after another takes minutes on a large card.
    detail::page_memory large(16 * page_bytes);
    auto formatting =
        System::format(window_, large.bytes().empty() ? sectors() : large.bytes(), how);
    const auto formatted = co_await std::move(formatting);
    if (window_.may_hold_memory())
      large.leak();
    if (!formatted)
      co_return why(formatted.error());
  }
  if (const cause failed = co_await mount(false))
    co_return failed;
  if (ours_.empty())
    co_return cause{};
  const auto made = co_await open_or_make(ours_);
  if (!made)
    co_return made.error();
  const auto synced = co_await volume_.sync();
  co_return synced ? cause{} : why(synced.error());
}

} // namespace vtr::drive
