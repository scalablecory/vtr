// How a drive finds, mounts, repairs and leaves its volume. The declarations and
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
  case partition::contents::unfinished_format: // identify() does not say these
  case partition::contents::not_read:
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
  if (open_ && (failed || (volume_.read_only() && !how.read_only) || how.from_copies != any_bytes_))
    drop(); // the medium was away, or nothing was written
  failed = cause{};
  held_ = &basic_drive::begin_held;
  if (!open_) {
    now.opened = true;
    any_bytes_ = how.from_copies;
    failed = co_await open_volume(how.read_only, &basic_drive::repair_volume, repairs::ours);
    // Then its files are there to be read, and each change says why it does not make it.
    if (failed == cause(volume_error::reads_copy)) {
      any_bytes_ = how.from_copies;
      failed = co_await open_volume(true, nullptr, repairs::ours);
      only_to_read_ = !failed;
    }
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
  return repair_for_person(&basic_drive::repair_volume, repairs::any);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::repair_from_copies() {
  return repair_for_person(&basic_drive::repair_by_name, repairs::named);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::repair_for_person(mender mends, repairs which) {
  co_await turns_.wait();
  call now(*this);
  now.of_person();
  cause failed;
  bool repaired = false;
  const bool stays = open_;
  if (open_ && only_reads()) {
    failed = volume_error::read_only; // on the next medium too
  } else if (open_) {
    failed = co_await same_medium();
    if (failed || only_to_read_)
      drop();
    failed = cause{};
  }
  if (!open_) {
    now.opened = true;
    report_.reset(); // of an earlier call
    failed = co_await open_volume(false, mends, which);
    repaired = report_.has_value();
    now.opened = !stays;
  }
  // Also a volume that needs none: a person asked for it.
  if (!failed && !repaired) {
    task<cause> mending = (this->*mends)();
    failed = co_await std::move(mending);
  }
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
auto basic_drive<D, System, Clock>::same_medium(bool may_be_unreadable) -> task<cause> {
  if (std::exchange(asked_, false))
    co_return cause{};
  if constexpr (detail::tells_of_medium<D> || detail::counts_medium<D>) {
    if (detail::has_to_be_asked(window_.device()) ||
        (detail::counts_medium<D> && window_.failure())) {
      const std::uint32_t size = window_.geometry().block_size;
      for (int left = tries;;) {
        window_.forget_failure();
        // Any block will do. The first one may be the one that cannot be read, and the next is its
        // copy.
        const std::uint64_t at = (tries - left) % 2 == 0 ? 0 : System::first_block_copy;
        const auto got =
            co_await window_.read_blocks(at, 1, vtr::lease::borrow(work().first(size)));
        if (got.status)
          break;
        const bool is_gone = detail::medium_is_gone(got.status.error());
        --left;
        if (left == 0 && !is_gone && may_be_unreadable)
          break; // the medium has answered, and the number is of the one that did
        if (left == 0 || is_gone)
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
  const bool read_only = only_reads();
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
  if (open_)
    read_copy_ = volume_.reads_copy();
  volume_.abandon();
  open_ = lent_ = asked_ = broken_off_ = only_to_read_ = any_bytes_ = false;
  window_.mounted(nullptr);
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
    return true;              // table_failure() has made a device's failure of the table's `io`
  case cause::origin::volume: // reads_copy: what is on it is not known
    return !may_try_again(c) && c != cause(volume_error::reads_copy);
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
  cause failed = co_await find_volume(nullptr, true);
  if (!failed && beside_damaged_)
    failed = co_await is_shown_ours();
  if (!failed)
    failed = co_await mount(read_only);
  if (!failed && mends != nullptr && volume_.needs_repair()) { // one mounted to read never does
    const bool by_copy = volume_.geometry().from_backup;
    if (which == repairs::ours || (which == repairs::any && by_copy)) {
      auto ours = step_result<bool>(false);
      if (!ours_.empty())
        ours = co_await is_there(ours_);
      if (!ours)
        failed = ours.error();
      else if (!*ours)
        failed = by_copy ? cause(volume_error::reads_copy) : cause(error::needs_repair);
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
  window_.mounted(&seen_);
  read_copy_ = false;
  owner_ = other_owner::none;
  cause failed;
  bool by_copy = false;
  for (bool again = false;; again = true) {
    auto mounting = System::mount(volume_, window_, sectors(), read_only, any_bytes_);
    const auto mounted = co_await std::move(mounting);
    open_ = mounted.has_value();
    if (!open_ && mounted.error() == System::no_volume && window_.has_all())
      co_return co_await what_is_there();
    failed = open_ ? cause{} : why(mounted.error());
    by_copy = open_ && volume_.geometry().from_backup;
    if (again || !((open_ && volume_.reads_copy()) || may_try_again(failed)))
      break;
    // One read that failed once is no reason to do without what the volume says first. From the
    // beginning, and on the same medium.
    volume_.abandon();
    open_ = false;
    failed = co_await same_medium(true);
    if (failed)
      co_return failed;
  }
  if (by_copy)
    owner_ = co_await find_other_owner();
  // A read that failed may have been the first one of another medium, and nothing after it has
  // shown that it was not.
  if (open_ && (by_copy || window_.failure()))
    failed = co_await same_medium(true);
  if (!failed && owner_ == other_owner::found)
    failed = errc::io_failure; // as without a copy: nobody can say what the first block held
  if (open_ && failed) {
    volume_.abandon();
    open_ = false;
  }
  if (open_ && !read_only && !volume_.needs_repair())
    repair_failures_ = 0; // somebody else may have repaired it
  co_return failed;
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
auto basic_drive<D, System, Clock>::find_volume(volumes_there* out_there, bool asks_copy)
    -> task<cause> {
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
      // A first copy that could not be read may be sound: that is the device's failure.
      if (found ? found->primary != partition::copy_state::unreadable
                : found.error() != partition::error::io)
        break;
    }
    if (looked) {
      const errc code = window_.failure() ? *window_.failure() : errc::not_connected;
      if (asks_copy && !found && partition_.empty() && !detail::medium_is_gone(code)) {
        // mount() looks whether the disk is another's by now.
        beside_damaged_ = false;
        if constexpr (std::is_void_v<Other>) {
          const bool is_whole = co_await copy_says<System>(0, shape.block_count);
          if (is_whole)
            co_return cause{};
        } else {
          const bool counted = co_await count_copies<Other>(*out_there, 0, shape.block_count);
          if (counted)
            co_return cause{};
        }
      }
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
    auto counting = count_volumes<Other>(*found, *out_there, asks_copy);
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
      if (const cause failed = co_await read_first_block(part.first)) {
        if (!asks_copy || failed == cause(error::no_medium) || !detail::is_for_files(part))
          co_return failed;
        const bool begins = co_await copy_says<System>(part.first, part.count);
        if (!begins)
          co_return failed;
      } else if (!System::begins_volume(first_block(), window_.geometry().block_size, part.count)) {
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
  if (found->k == partition::kind::gpt && found->primary != partition::copy_state::sound)
    co_return error::first_copy_damaged;
  if (chosen == nullptr)
    co_return partition_.empty() ? error::other_partitions : error::no_such_partition;
  window_.take(chosen->first, chosen->count);
  for_files_ = detail::is_for_files(*chosen);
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
                                                  volumes_there& out_there, bool asks_copy)
    -> task<cause> {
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
    if (const cause failed = co_await read_first_block(part.first)) {
      if (!asks_copy || failed == cause(error::no_medium) || !detail::is_for_files(part))
        co_return failed;
      const bool counted = co_await count_copies<Other>(out_there, part.first, part.count);
      if (!counted)
        co_return failed;
      continue;
    }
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
task<volumes_there> basic_drive<D, System, Clock>::look(bool may_be_unreadable, bool asks_copy) {
  co_await turns_.wait();
  call now(*this);
  now.opened = true; // for the memory, however it ends
  drop();
  volumes_there there;
  const cause failed = co_await find_volume<Other>(&there, asks_copy);
  const bool is_enough = may_be_unreadable && failed.from == cause::origin::device &&
                         window_.geometry().block_count != 0;
  if (failed && !says_other_contents(failed) && !is_enough)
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

// --- repairing one ---

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::repair_volume() -> task<cause> {
  // What a card can no longer do, it is not asked at each call again, since a repair can read all
  // of it. But now and then: what failed can have been the plug.
  const std::uint32_t number = System::number_of(volume_.geometry());
  if (std::exchange(failing_volume_, number) != number)
    repair_failures_ = 0;
  if (!by_person_ && repair_failures_ >= tries && repair_failures_ % rests != 0) {
    repair_failed_ = true;
    co_return last_failure_;
  }
  const bool by_copy = volume_.geometry().from_backup;
  cause failed = volume_error::reads_copy;
  if (!by_copy || (System::restores_first_block && owner_ == other_owner::none))
    failed = co_await run_repair([this, by_copy](std::span<std::uint64_t> bits, report_type& out) {
      return System::repair(volume_, bits, out, by_copy, by_person_ ? ~0u : most_proven);
    });
  repair_failed_ = failed && !by_person_ && failed.from == cause::origin::volume;
  if (repair_failed_)
    last_failure_ = failed;
  else if (!failed)
    repair_failures_ = 0;
  co_return failed;
}

// repair_volume() for a person who has said that also the copies of what is lost are this volume's.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::repair_by_name() -> task<cause> {
  return run_repair([this](std::span<std::uint64_t> bits, report_type& out) {
    return System::repair_from_copies(volume_, bits, out);
  });
}

// `repair`: gives the volume's task, whose memory it gets.
template <io::block_device D, class System, class Clock>
template <class Repair>
auto basic_drive<D, System, Clock>::run_repair(Repair repair) -> task<cause> {
  const std::size_t words = System::repair_words(volume_.geometry());
  const detail::page_memory memory(words * sizeof(std::uint64_t));
  if (memory.bytes().empty())
    co_return cause::no_memory();
  auto* const bits = new (memory.bytes().data()) std::uint64_t[words];
  report_type report{};
  auto repairing = repair(std::span(bits, words), report);
  const auto repaired = co_await std::move(repairing);
  if (!repaired)
    co_return why(repaired.error());
  report_ = report;
  co_return cause{};
}

} // namespace vtr::drive
