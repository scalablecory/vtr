// The bodies of any_drive's member functions. Their declarations and contracts are in
// `../any_drive.hpp`, which includes this file at its end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/core/failure.hpp>

namespace vtr {

// --- which of the two ---

template <io::block_device D, class Clock>
auto any_drive<D, Clock>::held(bool goes_on) -> task<std::optional<kind>> {
  if (!is_open())
    co_return std::nullopt;
  const kind open_one = fat_.is_open() ? kind::fat : kind::exfat;
  if (!goes_on) {
    auto asking = open_one == kind::fat ? fat_.would_go_on() : exfat_.would_go_on();
    if (co_await std::move(asking))
      co_return std::nullopt;
  }
  co_return open_one;
}

template <io::block_device D, class Clock>
auto any_drive<D, Clock>::look() -> task<kind> {
  auto looking = fat_.template look<exfat::drive_system>();
  const drive::volumes_there there = co_await std::move(looking);
  if (is_unsure(there)) {
    auto choosing = choose_ours();
    co_return co_await std::move(choosing);
  }
  co_return there.other != 0 ? kind::exfat : kind::fat;
}

template <io::block_device D, class Clock>
auto any_drive<D, Clock>::choose_ours() -> task<kind> {
  bool on_fat = false, on_exfat = false;
  if (!ours_.empty()) {
    auto first = fat_.holds(ours_);
    on_fat = co_await std::move(first);
    auto second = exfat_.holds(ours_);
    on_exfat = co_await std::move(second);
  }
  if (on_fat == on_exfat)
    raise<invalid_argument>(drive::error::which_partition);
  co_return on_fat ? kind::fat : kind::exfat;
}

template <io::block_device D, class Clock>
auto any_drive<D, Clock>::pick(bool goes_on) -> task<kind> {
  auto asking = held(goes_on);
  if (const auto open_one = co_await std::move(asking))
    co_return *open_one;
  const bool stays = is_open(), read_only = only_reads();
  fat_.forget();
  exfat_.forget();
  auto looking = look();
  const kind found = co_await std::move(looking);
  if (stays) {
    auto opening = found == kind::fat ? fat_.open({.read_only = read_only})
                                      : exfat_.open({.read_only = read_only});
    co_await std::move(opening);
  }
  co_return found;
}

template <io::block_device D, class Clock>
template <class Work>
auto any_drive<D, Clock>::with(Work work, bool goes_on)
    -> decltype(work(std::declval<fat_drive&>())) {
  co_await turns_.wait();
  const call now(turns_);
  auto picking = pick(goes_on);
  const kind found = co_await std::move(picking);
  auto working = found == kind::fat ? work(fat_) : work(exfat_);
  co_return co_await std::move(working);
}

// --- the medium ---

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::open(drive::open_options how) {
  return with([how](auto& on) { return on.open(how); });
}

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::close() {
  co_await turns_.wait();
  const call now(turns_);
  if (is_open()) {
    auto closing = fat_.is_open() ? fat_.close() : exfat_.close();
    co_await std::move(closing);
  }
}

template <io::block_device D, class Clock>
task<bool> any_drive<D, Clock>::changed(io::cancel_token stop) {
  return fat_.changed(stop); // which of the two waits does not matter: both look at each call
}

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::repair() {
  co_await turns_.wait();
  const call now(turns_);
  auto asking = held(only_reads()); // a drive that only reads refuses, also for the next medium
  std::optional<kind> on = co_await std::move(asking);
  const bool reopens = !on && is_open();
  if (!on) {
    fat_.forget();
    exfat_.forget();
    auto looking = look();
    on = co_await std::move(looking);
  }
  auto repairing = *on == kind::fat ? fat_.repair() : exfat_.repair();
  co_await std::move(repairing);
  if (reopens) {
    auto opening = *on == kind::fat ? fat_.open() : exfat_.open();
    co_await std::move(opening);
  }
}

template <io::block_device D, class Clock>
std::optional<any_repair> any_drive<D, Clock>::last_repair() noexcept {
  const auto fat = fat_.last_repair();
  const auto exfat = exfat_.last_repair();
  if (!fat && !exfat)
    return std::nullopt;
  any_repair both;
  if (fat) {
    both.files_cut = fat->tails + fat->sizes_cut + fat->first_clusters_cleared;
    both.removed = fat->entries_removed;
    both.clusters_freed = fat->clusters_freed;
  }
  if (exfat) {
    both.files_cut += exfat->chains_cut;
    both.files_unsure = exfat->notes;
    both.removed += exfat->sets_removed + exfat->broken_removed;
    both.clusters_freed += exfat->clusters_freed;
  }
  return both;
}

template <io::block_device D, class Clock>
auto any_drive<D, Clock>::pick_for_format(bool whole) -> task<kind> {
  auto looking = fat_.template look<exfat::drive_system>();
  const drive::volumes_there there = co_await std::move(looking);
  if (whole) { // look() has found the medium, or has thrown
    const io::block_geometry shape = device_->geometry();
    co_return shape.block_count > most_for_fat / shape.block_size ? kind::exfat : kind::fat;
  }
  if (is_unsure(there)) {
    auto choosing = choose_ours();
    co_return co_await std::move(choosing);
  }
  if (there.own != 0)
    co_return kind::fat;
  co_return there.other != 0 || there.bytes > most_for_fat ? kind::exfat : kind::fat;
}

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::erase_and_format(any_format how) {
  return make_volume(how, false);
}

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::erase_whole_disk(any_format how) {
  return make_volume(how, true);
}

template <io::block_device D, class Clock>
auto any_drive<D, Clock>::make_volume(any_format how, bool whole) -> task<void> {
  co_await turns_.wait();
  const call now(turns_);
  const bool stays = is_open();
  fat_.forget();
  exfat_.forget();
  auto picking = pick_for_format(whole);
  const kind made = co_await std::move(picking);
  const char* const fat_label = *how.label != '\0' ? how.label : fat::format_options{}.label;
  const auto format = [&](auto& on, auto options) {
    return whole ? on.erase_whole_disk(options) : on.erase_and_format(options);
  };
  auto formatting = made == kind::fat ? format(fat_, fat::format_options{.label = fat_label})
                                      : format(exfat_, exfat::format_options{.label = how.label});
  co_await std::move(formatting);
  if (stays) {
    auto opening = made == kind::fat ? fat_.open() : exfat_.open();
    co_await std::move(opening);
  }
}

template <io::block_device D, class Clock>
task<std::uint64_t> any_drive<D, Clock>::free_bytes() {
  return with([](auto& on) { return on.free_bytes(); });
}

template <io::block_device D, class Clock>
bool any_drive<D, Clock>::set_time(const drive::date_time& now) noexcept
  requires std::same_as<Clock, drive::no_clock>
{
  const auto as = [&now]<class Time>(Time) {
    return Time{.year = now.year,
                .month = now.month,
                .day = now.day,
                .hour = now.hour,
                .minute = now.minute,
                .second = now.second};
  };
  return fat_.set_time(as(fat::calendar_time{})) && exfat_.set_time(as(exfat::calendar_time{}));
}

// --- files ---

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::append(std::string_view path, std::span<const std::byte> bytes) {
  return with([path, bytes](auto& on) { return on.append(path, bytes); });
}

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::keep(std::string_view path, std::span<const std::byte> bytes) {
  return with([path, bytes](auto& on) { return on.keep(path, bytes); }, true);
}

template <io::block_device D, class Clock>
task<std::optional<std::span<std::byte>>> any_drive<D, Clock>::load(std::string_view path,
                                                                    std::span<std::byte> memory) {
  return with([path, memory](auto& on) { return on.load(path, memory); });
}

template <io::block_device D, class Clock>
task<std::optional<std::string_view>> any_drive<D, Clock>::load(std::string_view path,
                                                                std::span<char> memory) {
  return with([path, memory](auto& on) { return on.load(path, memory); });
}

template <io::block_device D, class Clock>
task<std::optional<std::span<std::byte>>>
any_drive<D, Clock>::read(std::string_view path, std::uint64_t at, std::span<std::byte> memory) {
  return with([path, at, memory](auto& on) { return on.read(path, at, memory); }, at != 0);
}

template <io::block_device D, class Clock>
task<std::optional<std::string_view>>
any_drive<D, Clock>::read(std::string_view path, std::uint64_t at, std::span<char> memory) {
  return with([path, at, memory](auto& on) { return on.read(path, at, memory); }, at != 0);
}

template <io::block_device D, class Clock>
task<drive::listing> any_drive<D, Clock>::list(std::string_view path, drive::list_options how) {
  return with([path, how](auto& on) { return on.list(path, how); });
}

template <io::block_device D, class Clock>
task<void> any_drive<D, Clock>::make_directory(std::string_view path) {
  return with([path](auto& on) { return on.make_directory(path); });
}

template <io::block_device D, class Clock>
task<bool> any_drive<D, Clock>::remove(std::string_view path) {
  return with([path](auto& on) { return on.remove(path); }, true);
}

template <io::block_device D, class Clock>
task<bool> any_drive<D, Clock>::holds(std::string_view path) {
  co_await turns_.wait();
  const call now(turns_);
  // Each of them says false for a disk of the other kind. An open one is asked alone, if it still
  // is open then: the medium may be another one.
  bool there = false;
  if (exfat_.is_open()) {
    auto asking = exfat_.holds(path);
    there = co_await std::move(asking);
    if (there || exfat_.is_open())
      co_return there;
  }
  auto first = fat_.holds(path);
  there = co_await std::move(first);
  if (there || fat_.is_open())
    co_return there;
  auto second = exfat_.holds(path);
  there = co_await std::move(second);
  co_return there;
}

} // namespace vtr
