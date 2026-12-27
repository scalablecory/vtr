// How a drive erases: what it takes, the look for data that nobody has spoken of, and the new
// volume (decision 0267). The declarations and contracts are in `../drive.hpp`, which includes this
// file at its end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/drive/detail/open_impl.hpp>
#include <vtr/drive/drive.hpp>
#include <vtr/partition/find_data.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::drive {

// --- the public calls ---

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_and_format(typename System::format_options how) {
  auto erasing = erase(how, {.what = takes::volume});
  (void)co_await std::move(erasing);
}

template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::erase_and_format(typename System::format_options how,
                                                           look_options look) {
  return erase(how, {.what = takes::volume, .look = look});
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_partition(partition_there shown,
                                                          typename System::format_options how) {
  auto erasing = erase(how, {.what = takes::partition, .shown = &shown});
  (void)co_await std::move(erasing);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::erase_whole_disk(typename System::format_options how) {
  auto erasing = erase(how, {.what = takes::disk});
  (void)co_await std::move(erasing);
}

template <io::block_device D, class System, class Clock>
task<partition_there> basic_drive<D, System, Clock>::partition_to_erase() {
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
    failed = co_await read_first_block(0);
  if (failed)
    detail::raise_cause(failed);
  there.holds = first_block_says();
  if (there.holds == partition::contents::nothing_known) {
    detail::page_memory large(look_bytes);
    erasure looking;
    failed = co_await look_for_data(looking, large.bytes().empty() ? sectors() : large.bytes());
    if (window_.may_hold_memory())
      large.leak();
    if (failed == cause(error::may_hold_files))
      there.holds = partition::contents::something_else;
    else if (failed)
      detail::raise_cause(failed);
  } else if (!partition::is_volume(there.holds) &&
             there.holds != partition::contents::unfinished_format) {
    there.holds = partition::contents::something_else; // a table in a partition is no disk's
  }
  co_return there;
}

// --- one call ---

// False when it was stopped before the first write.
template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::erase(typename System::format_options how, erasure what) {
  co_await turns_.wait();
  call now(*this);
  now.opened = !open_;
  drop();
  cause failed = co_await make_volume(how, what);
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
    unclear = co_await choose(now);
    if ((unclear && !says_other_contents(unclear)) ||
        detail::medium_number(window_.device()) == before)
      break;
    if (--left == 0) {
      unclear = error::was_away;
      break;
    }
  }
  if (!unclear) {
    detail::page_memory large(look_bytes);
    const std::span<std::byte> memory = large.bytes().empty() ? sectors() : large.bytes();
    if (now.needs_look)
      unclear = co_await is_free(now, memory);
    // What was looked at is what is written over.
    if (!unclear && !now.stopped)
      unclear = co_await same_medium();
    if (!unclear && !now.stopped) {
      // Such a device goes on by itself with a medium that was away, and that one is somebody's.
      if constexpr (detail::counts_medium<D>)
        window_.stop_at_failure(true);
      auto formatting = System::format(window_, memory, how);
      const auto formatted = co_await std::move(formatting);
      if (!formatted)
        unclear = why(formatted.error());
      window_.stop_at_failure(false);
    }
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

// Takes the blocks that are to be erased, by the table and by first blocks.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::choose(erasure& now) -> task<cause> {
  now.needs_look = false;
  if (now.what == takes::partition) {
    partition_there there;
    const cause failed = co_await find_partition(there);
    if (failed)
      co_return failed;
    co_return there.is_same_as(*now.shown) ? cause{} : cause(error::not_as_shown);
  }
  cause unclear = co_await find_volume();
  if (now.what == takes::disk) {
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
  if (!unclear && beside_damaged_)
    co_return co_await is_shown_ours();
  if (unclear == cause(error::other_partitions)) {
    unclear = co_await find_room();
    now.needs_look = true;
  } else if (!unclear) {
    // The only one with a volume was found by that; one with the name, or a disk without a table,
    // may hold anything.
    now.needs_look = window_.has_all() || !partition_.empty();
  } else if (unclear.from == cause::origin::table && partition_.empty()) {
    // A format of the whole disk that was cut off can leave half of a table.
    window_.take_all();
    if (const cause failed = co_await read_first_block(0))
      co_return failed;
    if (first_block_says() == partition::contents::unfinished_format)
      co_return cause{};
  }
  co_return unclear;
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

// Takes the partition that options::partition names, or the only one of the table, whatever its
// type and whatever is in it.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_partition(partition_there& there) -> task<cause> {
  // For the medium, the memory, and what is wrong with the table.
  const cause first = co_await find_volume();
  if (first && first != cause(error::other_partitions) && first != cause(error::which_partition) &&
      first != cause(error::no_such_partition))
    co_return first;
  window_.take_all();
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
  there.part = *only;
  there.bytes = only->count * window_.geometry().block_size;
  there.disk = found->disk_guid;
  if (!has_gpt)
    store_le32(reinterpret_cast<std::byte*>(there.disk.bytes.data()), found->disk_signature);
  there.medium = detail::medium_number(window_.device());
  window_.take(only->first, only->count);
  co_return cause{};
}

// Whether nothing speaks against writing over what was chosen: may_hold_files when something does.
// A volume that begins in its first block may go, also one that a format which was cut off has
// left; else all of it that is looked at is blank, but for a table without a partition.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::is_free(erasure& now, std::span<std::byte> memory)
    -> task<cause> {
  if (const cause failed = co_await read_first_block(0))
    co_return failed;
  const partition::contents first = first_block_says();
  if (partition::is_volume(first) || first == partition::contents::unfinished_format)
    co_return cause{};
  if (window_.has_all()) {
    // Between a table and its partitions there can be other programs, and an empty one has none.
    const cause there = co_await what_is_there();
    if (there == cause(error::lost_table) || !says_other_contents(there))
      co_return there;
  }
  const bool has_empty_table = window_.has_all() && (first == partition::contents::empty_table ||
                                                     first == partition::contents::table);
  if (first != partition::contents::nothing_known && !has_empty_table) {
    if (now.look.out_found != nullptr)
      now.look.out_found->emplace(); // in the first block
    co_return error::may_hold_files;
  }
  co_return co_await look_for_data(now, memory);
}

// may_hold_files when something is written behind the first block of what was chosen.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::look_for_data(erasure& now, std::span<std::byte> memory)
    -> task<cause> {
  vtr::lease scratch = vtr::lease::borrow(memory);
  auto looking = partition::find_data(window_, scratch, 1, now.look.stop);
  const auto found = co_await std::move(looking);
  if (!found)
    co_return window_.failure() ? device_failure(*window_.failure()) : cause(found.error());
  now.stopped = found->what == partition::data_search::stopped;
  if (found->what != partition::data_search::data)
    co_return cause{};
  if (now.look.out_found != nullptr)
    now.look.out_found->emplace(found->block * window_.geometry().block_size);
  co_return error::may_hold_files;
}

} // namespace vtr::drive
