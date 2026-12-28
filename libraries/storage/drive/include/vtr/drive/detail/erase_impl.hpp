// How a drive erases: what it takes, what speaks against that, and the new volume (decision 0267).
// The declarations and contracts are in `../drive.hpp`, which includes this file at its end.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/drive/detail/open_impl.hpp>
#include <vtr/drive/drive.hpp>
#include <vtr/partition/crc32.hpp>
#include <vtr/partition/find_data.hpp>
#include <vtr/partition/foreign_marks.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/partition/whole_volume.hpp>

namespace vtr::drive {

namespace detail {

// Whether all of it is zeros, or all of it ones.
constexpr bool is_blank(std::span<const std::byte> bytes) noexcept {
  return bytes.empty() || ((bytes[0] == std::byte{0} || bytes[0] == std::byte{0xff}) &&
                           std::ranges::all_of(bytes, [&](std::byte b) { return b == bytes[0]; }));
}

// Whether the MBR in front of a GPT names a partition of its own, which the GPT knows nothing of.
constexpr bool names_another(std::span<const std::byte> block) noexcept {
  for (std::size_t i = 0; i < 4; ++i) {
    const std::byte type = block[partition::mbr_entry_offset + 16 * i + 4];
    if (type != std::byte{0} && type != std::byte{0xee})
      return true;
  }
  return false;
}

} // namespace detail

// --- the public calls ---

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_and_format(typename System::format_options how) {
  auto erasing = erase_and_format(how, look_options{});
  (void)co_await std::move(erasing);
}

template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::erase_and_format(typename System::format_options how,
                                                           look_options look) {
  return erase(how, {.what = takes::volume,
                     .choose = &basic_drive::choose_volume,
                     .is_free = &basic_drive::is_free,
                     .look = look});
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_partition(partition_there shown,
                                                          typename System::format_options how) {
  auto erasing =
      erase(how, {.what = takes::partition, .choose = &basic_drive::choose_shown, .shown = &shown});
  (void)co_await std::move(erasing);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_whole_disk(typename System::format_options how) {
  auto erasing = erase(how, {.what = takes::disk, .choose = &basic_drive::choose_disk});
  (void)co_await std::move(erasing);
}

template <io::block_device D, class System, class Clock>
task<partition_there> basic_drive<D, System, Clock>::partition_to_erase(io::cancel_token stop) {
  if (open_) {
    auto closing = close();
    co_await std::move(closing);
  }
  co_await turns_.wait();
  call now(*this);
  now.opened = true; // for the memory, however it ends
  drop();            // another call may have opened it
  partition_there there;
  cause failed = co_await find_partition(there);
  if (!failed)
    failed = co_await what_it_holds(there, stop);
  if (failed)
    detail::raise_cause(failed);
  co_return there;
}

// --- one call ---

// False when it was stopped before the first write.
template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::erase(typename System::format_options how, erasure what) {
  if (what.look.out_found != nullptr)
    what.look.out_found->reset();
  co_await turns_.wait();
  call now(*this);
  now.opened = !open_;
  drop();
  what.stopped = what.look.stop.requested();
  cause failed;
  if (!what.stopped)
    failed = co_await make_volume(how, what);
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
  co_return !what.stopped;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::make_volume(typename System::format_options how, erasure& now)
    -> task<cause> {
  cause unclear;
  // Until all that was read for the choice is of one medium, the one that seen_ names.
  for (int left = tries;;) {
    const auto before = detail::medium_number(window_.device());
    seen_.opened(window_.device());
    resend_ =
        nullptr; // it was for the medium that seen_ named, and the new volume is written whole
    task<cause> choosing = (this->*now.choose)(now); // in two steps, as in begin()
    unclear = co_await std::move(choosing);
    if ((unclear && !says_other_contents(unclear)) ||
        detail::medium_number(window_.device()) == before)
      break;
    if (--left == 0) {
      unclear = error::was_away;
      break;
    }
  }
  if (!unclear && window_.geometry().read_only)
    unclear = volume_error::read_only; // before a look that takes long
  if (!unclear) {
    detail::page_memory large(look_bytes);
    const std::span<std::byte> memory = large.bytes().empty() ? sectors() : large.bytes();
    if (now.what == takes::volume) {
      task<cause> looking = (this->*now.is_free)(now, memory);
      unclear = co_await std::move(looking);
    }
    // What was looked at is what is written over.
    if (!unclear && !now.stopped)
      unclear = co_await same_medium(now.what != takes::volume);
    // Once more here, whatever was looked at: from here on it writes.
    now.stopped = now.stopped || (!unclear && now.look.stop.requested());
    if (!unclear && !now.stopped)
      unclear = co_await make_format(how, now, memory);
    if (window_.may_hold_memory())
      large.leak();
  }
  if (unclear || now.stopped) {
    drop();
    co_return unclear;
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

// Writes the new volume over what was chosen.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::make_format(typename System::format_options how, erasure& now,
                                                std::span<std::byte> memory) -> task<cause> {
  cause failed;
  for (bool again = true;;) {
    // Such a device goes on by itself with a medium that was away, and that one is somebody's.
    if constexpr (detail::counts_medium<D>)
      window_.stop_at_failure(true);
    auto formatting = System::format(window_, memory, how);
    const auto formatted = co_await std::move(formatting);
    failed = formatted ? cause{} : why(formatted.error());
    window_.stop_at_failure(false);
    window_.skip_reads(false);
    if constexpr (!detail::counts_medium<D>) {
      co_return failed;
    } else {
      // A block that cannot be read was the last request then. A person has said that all of this
      // may go, so nothing has to be read: if the medium is the same, once more without that.
      if (!failed || !again || now.what == takes::volume || !window_.failure())
        co_return failed;
      again = false;
      if (const cause other = co_await same_medium(true))
        co_return other;
      window_.skip_reads(true);
    }
  }
}

// The three choices: each takes the blocks that are to be erased, by the table and by first blocks.
//
// The partition that a person has seen, when it is still as it was shown.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::choose_shown(erasure& now) -> task<cause> {
  partition_there there;
  cause failed = co_await find_partition(there);
  if (!failed && !there.is_same_as(*now.shown))
    failed = error::not_as_shown;
  if (!failed)
    failed = co_await what_it_holds(there, {});
  if (!failed && !there.holds_the_same(*now.shown))
    failed = error::not_as_shown;
  co_return failed;
}

// The whole disk, whatever is on it.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::choose_disk(erasure&) -> task<cause> {
  cause unclear = co_await find_volume();
  // A disk that cannot be read in one place may be erased all the same: the first write says
  // whether it can be written.
  const bool is_there = !memory_.bytes().empty() && unclear.from == cause::origin::device;
  if (!unclear || says_other_contents(unclear) || is_there) {
    window_.forget_failure();
    unclear = partition_.empty() ? cause{} : cause(error::no_such_partition);
  }
  window_.take_all();
  co_return unclear;
}

// The one place where a volume of this kind is, or could be. is_free() has to look at it still.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::choose_volume(erasure& now) -> task<cause> {
  now.has_empty_gpt = false;
  cause unclear = co_await find_volume();
  if (unclear == cause(error::other_partitions))
    co_return co_await find_room(now);
  if (!unclear && beside_damaged_)
    unclear = co_await is_shown_ours();
  // Linux's RAID and others keep the first block of a volume that was there before.
  if (!unclear && !window_.has_all() && !for_files_)
    unclear = met_data(now.look, 0);
  co_return unclear;
}

// Where a new volume goes on a disk whose partitions hold none that open() would take: in the only
// one of a type for files. On a disk whose table is empty it is the whole disk.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_room(erasure& now) -> task<cause> {
  window_.take_all();
  vtr::lease block = vtr::lease::borrow(sectors());
  auto reading = partition::read_table(window_, block);
  const auto found = co_await std::move(reading);
  if (!found)
    co_return window_.failure() ? device_failure(*window_.failure()) : cause(found.error());
  if (found->partitions().empty()) {
    // One of the old kind has an entry then, of a partition for others that nothing says a word of.
    // A GPT's own MBR may have one too.
    if (found->k != partition::kind::gpt)
      co_return error::other_partitions;
    if (const cause failed = co_await read_first_block(0))
      co_return failed;
    now.has_empty_gpt = !detail::names_another(first_block());
    co_return now.has_empty_gpt ? cause{} : cause(error::other_partitions);
  }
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
  if (const cause failed = co_await fits_block_size(*only))
    co_return failed == cause(error::may_hold_files) ? met_data(now.look, 0) : failed;
  window_.take(only->first, only->count);
  co_return cause{};
}

// may_hold_files when the table was written for blocks of 512 bytes, and this reader has larger
// ones: a volume begins where the partition does if one counts so.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::fits_block_size(const partition::partition_info& part)
    -> task<cause> {
  const std::uint64_t size = window_.geometry().block_size, at = part.first * 512;
  if (size == 512 || part.mbr_type == 0) // a GPT is not found at all then
    co_return cause{};
  if (const cause failed = co_await read_first_block(at / size))
    co_return failed;
  const auto there = first_block().subspan(static_cast<std::size_t>(at % size), 512);
  co_return partition::volume_in(there) ? cause(error::may_hold_files) : cause{};
}

// Takes the partition that options::partition names, or the only one of the table, whatever its
// type and whatever is in it.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_partition(partition_there& there) -> task<cause> {
  // For the medium, the memory, and what is wrong with the table.
  const cause first = co_await find_volume();
  if (first && first != cause(error::other_partitions) && first != cause(error::which_partition) &&
      first != cause(error::no_such_partition) &&
      (window_.geometry().block_count == 0 || memory_.bytes().empty() ||
       first.from != cause::origin::device)) // the first block of a partition may be unreadable
    co_return first;
  window_.take_all();
  window_.forget_failure();
  vtr::lease block = vtr::lease::borrow(sectors());
  auto reading = partition::read_table(window_, block);
  const auto found = co_await std::move(reading);
  if (!found)
    co_return window_.failure() ? device_failure(*window_.failure()) : cause(found.error());
  const bool has_gpt = found->k == partition::kind::gpt;
  if (has_gpt && found->primary == partition::copy_state::unreadable && window_.failure())
    co_return device_failure(*window_.failure());
  if (has_gpt && found->primary != partition::copy_state::sound)
    co_return error::first_copy_damaged;
  if (found->dropped != 0)
    co_return error::which_partition; // one that is not in the list could be meant
  const partition::partition_info* only = nullptr;
  for (const partition::partition_info& part : found->partitions()) {
    if (!partition_.empty() && !detail::has_name(part, partition_))
      continue;
    if (only != nullptr)
      co_return error::which_partition;
    only = &part;
  }
  if (only == nullptr)
    co_return error::no_such_partition;
  if (!may_be_meant(*only)) // without the name of one from which a PC starts
    co_return error::other_partitions;
  if (const cause failed = co_await fits_block_size(*only))
    co_return failed;
  there.part = *only;
  there.bytes = only->count * window_.geometry().block_size;
  there.disk = found->disk_guid;
  if (!has_gpt)
    store_le32(reinterpret_cast<std::byte*>(there.disk.bytes.data()), found->disk_signature);
  there.medium = detail::medium_number(window_.device());
  window_.take(only->first, only->count);
  co_return cause{};
}

// Fills in what is in the partition that find_partition() took. It fails only for a medium that is
// gone: what cannot be read is said.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::what_it_holds(partition_there& there, io::cancel_token stop)
    -> task<cause> {
  using partition::contents;
  there.holds = contents::not_read;
  cause failed = co_await read_first_block(0);
  if (!failed) {
    there.first_block = partition::crc32(first_block());
    contents first = first_block_says();
    erasure looking{.look = {.stop = stop}};
    if (first == contents::nothing_known || first == contents::unfinished_format ||
        partition::is_volume(first)) {
      detail::page_memory large;
      if (first == contents::nothing_known)
        large = detail::page_memory(look_bytes);
      const std::span<std::byte> memory = large.bytes().empty() ? sectors() : large.bytes();
      failed = co_await look_through(first, looking, memory);
      if (window_.may_hold_memory())
        large.leak();
    } else {
      failed = error::may_hold_files; // a table in a partition is no disk's
    }
    if (failed == cause(error::may_hold_files)) {
      failed = cause{};
      first = contents::something_else;
    }
    if (!failed && !looking.stopped)
      there.holds = first;
  }
  if (failed == cause(error::no_medium))
    co_return failed;
  window_.forget_failure();
  co_return cause{};
}

// Whether nothing speaks against writing over what was chosen: may_hold_files when something does.
// A volume that is really there may go, also one that a format which was cut off has begun; else
// all of it that is looked at is blank, but for a table without a partition.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::is_free(erasure& now, std::span<std::byte> memory)
    -> task<cause> {
  if (const cause failed = co_await read_first_block(0))
    co_return failed;
  const partition::contents first = first_block_says();
  if (partition::is_volume(first) || first == partition::contents::unfinished_format)
    co_return co_await look_through(first, now, memory);
  const bool has_all = window_.has_all();
  // A program may stand in the first 512 bytes, before the table, and nothing behind it.
  const bool has_empty_table =
      has_all && (first == partition::contents::empty_table ||
                  (first == partition::contents::table && now.has_empty_gpt));
  const bool is_blank = first == partition::contents::nothing_known;
  if (has_empty_table && !detail::is_blank(first_block().subspan(512)))
    co_return met_data(now.look, 512);
  bool is_lost = false; // a GPT is there, and block 0 does not lead to it
  if (has_all) {
    const cause there = co_await what_is_there();
    if (!says_other_contents(there))
      co_return there;
    is_lost = there == cause(error::lost_table);
  }
  if (!is_blank && !has_empty_table)
    co_return is_lost ? cause(error::lost_table) : met_data(now.look, 0);
  const cause met = co_await look_through(partition::contents::nothing_known, now, memory);
  if (!is_lost || met != cause(error::may_hold_files))
    co_return met;
  // Not one without partitions, which a format that was cut off can have parted from its block 0.
  if (now.look.out_found != nullptr)
    now.look.out_found->reset();
  co_return error::lost_table;
}

// may_hold_files when something speaks against writing over what was chosen, by what its first
// block says. A volume has to be there, and nothing that another system has written since. An
// unfinished format has only the second to fear: it wrote over the table and the first block of
// what was there, and perhaps over nothing else yet. Behind any other first block all has to be
// blank; `memory` is for that.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::look_through(partition::contents first, erasure& now,
                                                 std::span<std::byte> memory) -> task<cause> {
  const io::block_geometry shape = window_.geometry();
  partition::search_for_volume volume(shape, first);
  partition::search_for_mark marks(shape);
  partition::search_for_data data(shape, static_cast<std::uint32_t>(memory.size()), 1,
                                  now.look.stop);
  partition::search* question = &data;
  if (partition::is_volume(first))
    question = &volume;
  else if (first == partition::contents::unfinished_format)
    question = &marks;
  else if (const auto why = partition::search_for_data::cannot_ask(shape))
    co_return cause(*why);
  vtr::lease scratch = vtr::lease::borrow(question == &data ? memory : sectors());
  for (;;) {
    auto looking = partition::look(window_, scratch, *question);
    const auto looked = co_await std::move(looking);
    if (!looked)
      co_return window_.failure() ? device_failure(*window_.failure()) : cause(looked.error());
    if (question != &volume)
      break;
    if (!volume.is_whole())
      co_return met_data(now.look, 0);
    question = &marks;
  }
  if (question == &marks)
    co_return marks.found() ? met_data(now.look, marks.found()->at) : cause{};
  now.stopped = data.found().what == partition::data_search::stopped;
  if (data.found().what != partition::data_search::data)
    co_return cause{};
  co_return met_data(now.look, data.found().block * shape.block_size);
}

} // namespace vtr::drive
