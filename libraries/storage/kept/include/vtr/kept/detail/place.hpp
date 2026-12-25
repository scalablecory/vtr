// The protocol of a kept value (decision 0245 items 2 to 6), over bytes: what a program's
// place holds, and how a new copy gets there while an old one stands.
//
// The rule that all of it serves: an area is written over only when the other one holds a copy
// that is whole, confirmed since the last start or failure, and above it in rank whatever the
// first one may still show.
// - On blocks a copy is confirmed by writing its own bytes over it, and a flush.
// - On flash a copy counts from the mark behind it, which is programmed once the copy is. It is
//   confirmed by two more marks, each `confirmed_above` over the last. A new copy starts
//   `saved_above` over the one in force. An area has places for the marks of three broken saves
//   in a row and of the one that ends: `least_marks`. tests/kept_search.py reads these numbers
//   here and tries them against cells that show anything they may hold.
// - In flash the first save after a start writes a copy even of the value that is in force:
//   the area that it erases may have marks of a broken save that do not show at this start,
//   and that outrank whatever confirms the value (kept_search.py --skip-same).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/kept/detail/format.hpp>
#include <vtr/kept/detail/medium.hpp>
#include <vtr/kept/error.hpp>

namespace vtr::kept::detail {

inline constexpr std::uint64_t saved_above = 3;
inline constexpr std::uint64_t confirmed_above = 2;
inline constexpr unsigned confirming_marks = 2;
// No program counts this far: a copy above it was made to be the last one.
inline constexpr std::uint64_t last_rank_to_save_over =
    highest_rank - confirming_marks * confirmed_above - saved_above;
inline constexpr std::uint32_t least_marks = 9; // places for one copy's marks; more are used
inline constexpr std::uint32_t most_marks = 15; // where an area has them

// The memory of one call: whole pages, given back by whoever has the lease last.
inline lease take_pages(std::size_t bytes) {
  void* memory = alloc::pages::allocate(bytes);
  if (memory == nullptr)
    vtr::raise<vtr::out_of_space>(errc::no_buffer_space);
  const auto give_back = [](void* size, std::byte* storage) noexcept {
    alloc::pages::deallocate(storage, reinterpret_cast<std::uintptr_t>(size));
  };
  return lease(static_cast<std::byte*>(memory), static_cast<std::uint32_t>(bytes), give_back,
               reinterpret_cast<void*>(bytes));
}

// What one area shows.
struct sight {
  owner whose = owner::stranger;
  bool whole = false; // the copy is complete, and on flash a mark says so: `it` holds
  bool same = false;  // its value is the wanted one
  head it;
  std::uint64_t rank = 0;      // of the copy, or of its highest mark
  std::uint32_t last_mark = 0; // flash: the last place for a mark that is not blank, from 1
};
// Both areas.
struct view {
  std::array<sight, 2> area;
  bool blank = false; // flash: every cell of both reads as on a new chip
  // The area in force, or -1.
  [[nodiscard]] int in_force() const noexcept {
    if (!area[0].whole && !area[1].whole)
      return -1;
    return area[1].whole && (!area[0].whole || area[1].rank > area[0].rank) ? 1 : 0;
  }
  [[nodiscard]] bool any(owner who) const noexcept {
    return area[0].whose == who || area[1].whose == who;
  }
};

template <class Medium>
class place {
public:
  place(Medium medium, const name_field& name) noexcept : medium_(medium), name_(name) {}

  // Copies the value in force to `out`; false when there is none. With `to_replace` a save()
  // may then write over it although it has another version.
  task<bool> load(std::span<std::byte> out, std::uint32_t version, bool to_replace);
  task<void> save(std::span<const std::byte> value, std::uint32_t version);
  task<void> claim(std::uint32_t version);

private:
  // One call at a time; ends with the call's frame, whatever ended that.
  struct turn {
    explicit turn(bool& taken) noexcept : taken_(taken) {
      VTR_ASSERT(!taken && "kept: a call began while another one of the same object runs");
      taken_ = true;
    }
    turn(const turn&) = delete;
    ~turn() { taken_ = false; }
    bool& taken_;
  };
  // A copy, known by what it says of itself.
  struct copy_id {
    std::uint64_t rank = 0; // 0: none
    std::uint32_t check = 0;
    friend bool operator==(const copy_id&, const copy_id&) = default;
  };
  static copy_id id_of(const sight& copy) noexcept { return {copy.it.rank, copy.it.check}; }

  // --- the layout of an area --------------------------------------------------------------
  // From one mark to the next: a cut in one damages neither another one nor the copy.
  [[nodiscard]] std::uint32_t mark_step() const noexcept {
    return static_cast<std::uint32_t>(
        round_up(std::max<std::uint32_t>(mark_bytes, medium_.page()), unit()));
  }
  // What is programmed of it.
  [[nodiscard]] std::uint32_t mark_size() const noexcept {
    return static_cast<std::uint32_t>(round_up(mark_bytes, unit()));
  }
  // The first byte behind a copy of `size` bytes: on flash, where its marks begin.
  [[nodiscard]] std::uint64_t behind(std::uint32_t size) const noexcept {
    std::uint32_t whole = unit();
    if constexpr (Medium::is_flash)
      whole = mark_step();
    return round_up(std::uint64_t{head_bytes} + size, whole);
  }
  [[nodiscard]] std::uint32_t mark_places(std::uint32_t size) const noexcept {
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>((medium_.area_bytes() - behind(size)) / mark_step(), most_marks));
  }
  [[nodiscard]] std::uint32_t unit() const noexcept { return medium_.unit(); }
  // Whether an area holds a value of `size` bytes, on flash with its marks.
  [[nodiscard]] bool holds(std::uint64_t size) const noexcept {
    std::uint64_t marks = 0;
    if constexpr (Medium::is_flash)
      marks = std::uint64_t{least_marks} * mark_step();
    return size <= medium_.area_bytes() &&
           behind(static_cast<std::uint32_t>(size)) + marks <= medium_.area_bytes();
  }
  // The memory for a call with a value of `size` bytes. Throws no_room.
  [[nodiscard]] lease memory_for(std::size_t size) const {
    if (!medium_.fits() || size > 0xffffffff - 2 * head_bytes || !holds(size))
      vtr::raise<vtr::invalid_argument>(error::no_room);
    return take_pages(static_cast<std::size_t>(
        round_up(behind(static_cast<std::uint32_t>(size)), alloc::page_bytes)));
  }

  // --- reading ----------------------------------------------------------------------------
  // Reads the area again from its start, so that `into` holds the first `bytes` bytes, or some
  // more.
  task<void> read(unsigned area, std::uint64_t from, std::uint64_t bytes, lease& into) {
    into.clear();
    const std::uint64_t whole = Medium::is_flash ? bytes : round_up(bytes, unit());
    return medium_.read(area, from, static_cast<std::uint32_t>(whole), into);
  }
  task<void> look(unsigned area, std::span<const std::byte> wanted, lease& memory, sight& out);
  task<void> look_at_marks(unsigned area, lease& memory, sight& out);
  task<bool> is_blank(lease& memory);
  // Both areas, compared with `wanted`.
  task<view> look_at_both(std::span<const std::byte> wanted, lease& memory);
  // Throws when a program may not use what it sees, and says why. The area in force, or -1.
  static int usable(const view& seen);

  // --- writing ----------------------------------------------------------------------------
  // Makes sure that the copy in `area` outlasts what happens to the other one.
  task<void> confirm(unsigned area, lease& memory, sight& copy);
  // A new copy in `area`, which is given up for it.
  task<void> write(unsigned area, std::span<const std::byte> value, std::uint32_t version,
                   std::uint64_t rank, lease& memory);

  Medium medium_;
  name_field name_;
  copy_id sound_;       // the copy that was confirmed, or saved, and nothing has failed since
  copy_id replaceable_; // one of another version that load_as() has read
  bool taken_ = false;
};

// --- reading --------------------------------------------------------------------------------

template <class Medium>
task<void> place<Medium>::look_at_marks(unsigned area, lease& memory, sight& out) {
  // All of the places: one that reads as erased may have a broken mark, and a whole one behind it.
  for (std::uint32_t i = 0; i < mark_places(out.it.size); ++i) {
    co_await read(area, behind(out.it.size) + std::uint64_t{i} * mark_step(), mark_size(), memory);
    const std::span<const std::byte> bytes = memory.bytes();
    if (std::ranges::any_of(bytes, [](std::byte b) { return b != std::byte{0xff}; }))
      out.last_mark = i + 1;
    const std::optional<mark> found = parse_mark(bytes);
    if (found && found->check == out.it.check)
      out.rank = std::max(out.rank, found->rank);
  }
}

template <class Medium>
task<void> place<Medium>::look(unsigned area, std::span<const std::byte> wanted, lease& memory,
                               sight& out) {
  const std::uint64_t first = head_bytes + wanted.size();
  co_await read(area, 0, first, memory);
  const read_head found = parse_head(memory.bytes(), name_);
  if (found.whose == owner::stranger)
    co_return;
  // What a copy that is not whole says of its owner: our name is ours, another one is nobody's.
  out.whose = found.whose == owner::other ? owner::stranger : owner::us;
  const std::uint64_t all = std::uint64_t{head_bytes} + found.it.size;
  if (found.whose == owner::us ? !found.sound || !holds(found.it.size) : all > medium_.area_bytes())
    co_return;
  out.it = found.it;
  const std::size_t here = static_cast<std::size_t>(std::min<std::uint64_t>(all, memory.size()));
  std::uint32_t check = start_check(memory.bytes().first(here));
  out.same = out.it.size == wanted.size() &&
             std::ranges::equal(memory.bytes().subspan(head_bytes, wanted.size()), wanted);
  // A value of another size may be longer than what was read.
  for (std::uint64_t at = here; at < all;) {
    const std::uint64_t piece = std::min<std::uint64_t>(all - at, memory.capacity());
    co_await read(area, at, piece, memory);
    check = crc32_update(check, memory.bytes().first(static_cast<std::size_t>(piece)));
    at += piece;
  }
  if (crc32_final(check) != out.it.check)
    co_return;
  out.whose = found.whose;
  if (out.whose != owner::us)
    co_return;
  if constexpr (Medium::is_flash)
    co_await look_at_marks(area, memory, out);
  else
    out.rank = out.it.rank;
  out.whole = out.rank != 0;
}

template <class Medium>
task<bool> place<Medium>::is_blank(lease& memory) {
  for (unsigned area = 0; area < 2; ++area)
    for (std::uint64_t at = 0; at < medium_.area_bytes(); at += memory.capacity()) {
      co_await read(area, at, std::min<std::uint64_t>(medium_.area_bytes() - at, memory.capacity()),
                    memory);
      if (std::ranges::any_of(memory.bytes(), [](std::byte b) { return b != std::byte{0xff}; }))
        co_return false;
    }
  co_return true;
}

template <class Medium>
task<view> place<Medium>::look_at_both(std::span<const std::byte> wanted, lease& memory) {
  view seen;
  for (unsigned area = 0; area < 2; ++area)
    co_await look(area, wanted, memory, seen.area[area]);
  if constexpr (Medium::is_flash)
    if (!seen.any(owner::us) && !seen.any(owner::newer))
      seen.blank = co_await is_blank(memory);
  co_return seen;
}

template <class Medium>
int place<Medium>::usable(const view& seen) {
  if (seen.any(owner::newer))
    vtr::raise<vtr::state_conflict>(error::other_version);
  // Another program's whole copy beside one of ours: its place overlaps this one.
  if (seen.any(owner::other) || (!seen.any(owner::us) && !seen.blank))
    vtr::raise<vtr::state_conflict>(error::foreign);
  const int now = seen.in_force();
  // One broken copy alone is a first save that did not end. Two mean that there was a value.
  if (now < 0 && seen.area[0].whose == owner::us && seen.area[1].whose == owner::us)
    vtr::raise<vtr::malformed_data>(error::damaged);
  return now;
}

// --- writing --------------------------------------------------------------------------------

template <class Medium>
task<void> place<Medium>::confirm(unsigned area, lease& memory, sight& copy) {
  if constexpr (Medium::is_flash) {
    const std::uint32_t step = mark_step();
    if (copy.last_mark + confirming_marks > mark_places(copy.it.size))
      co_return; // more broken saves in a row than the promise covers
    for (unsigned i = 0; i < confirming_marks; ++i) {
      copy.rank += confirmed_above;
      memory.clear();
      const std::span<std::byte> bytes = memory.append(mark_size());
      std::ranges::fill(bytes, std::byte{0xff});
      write_mark(bytes, {.check = copy.it.check, .rank = copy.rank});
      co_await medium_.write(area, behind(copy.it.size) + std::uint64_t{copy.last_mark} * step,
                             memory);
      ++copy.last_mark;
    }
  } else {
    const std::size_t all = static_cast<std::size_t>(behind(copy.it.size));
    if (all > memory.capacity()) // an older version's value can be longer
      memory = take_pages(static_cast<std::size_t>(round_up(all, alloc::page_bytes)));
    co_await read(area, 0, all, memory);
    // What is written over the only good copy is looked at once more.
    if (crc32_final(start_check(memory.bytes().first(head_bytes + copy.it.size))) != copy.it.check)
      vtr::raise<vtr::io_failure>(errc::io_failure);
    co_await medium_.write(area, 0, memory);
    co_await medium_.flush();
  }
}

template <class Medium>
task<void> place<Medium>::write(unsigned area, std::span<const std::byte> value,
                                std::uint32_t version, std::uint64_t rank, lease& memory) {
  const auto size = static_cast<std::uint32_t>(value.size());
  if constexpr (Medium::is_flash)
    co_await medium_.erase(area);
  memory.clear();
  const std::span<std::byte> bytes = memory.append(static_cast<std::uint32_t>(behind(size)));
  std::ranges::fill(bytes, Medium::is_flash ? std::byte{0xff} : std::byte{0});
  const std::uint32_t check = write_copy(
      bytes, {.size = size, .rank = rank, .version = version, .empty = size == 0}, name_, value);
  if constexpr (Medium::is_flash) {
    std::uint64_t at = 0;
    for (const bool copy : {true, false}) { // the copy, and once it is there, its mark
      co_await medium_.write(area, at, memory);
      if (copy) {
        at = behind(size);
        memory.clear();
        const std::span<std::byte> behind_it = memory.append(mark_size());
        std::ranges::fill(behind_it, std::byte{0xff});
        write_mark(behind_it, {.check = check, .rank = rank});
      }
    }
    // The chip has said that it succeeded, not that the cells hold it.
    sight written;
    co_await look(area, value, memory, written);
    if (!written.whole || !written.same || written.rank != rank)
      vtr::raise<vtr::io_failure>(errc::io_failure);
  } else {
    co_await medium_.write(area, 0, memory);
    co_await medium_.flush();
  }
  sound_ = {rank, check};
}

// --- the calls ------------------------------------------------------------------------------

template <class Medium>
task<bool> place<Medium>::load(std::span<std::byte> out, std::uint32_t version, bool to_replace) {
  const turn mine(taken_);
  lease memory = memory_for(out.size());
  const view seen = co_await look_at_both(out, memory);
  const int now = usable(seen);
  if (now < 0 || seen.area[static_cast<unsigned>(now)].it.empty)
    co_return false;
  const sight& copy = seen.area[static_cast<unsigned>(now)];
  if (copy.it.version != version || copy.it.size != out.size())
    vtr::raise<vtr::state_conflict>(error::other_version);
  const std::size_t all = head_bytes + out.size();
  co_await read(static_cast<unsigned>(now), 0, all, memory);
  if (crc32_final(start_check(memory.bytes().first(all))) != copy.it.check)
    vtr::raise<vtr::io_failure>(errc::io_failure); // it was whole a moment ago
  std::memcpy(out.data(), memory.bytes().data() + head_bytes, out.size());
  if (to_replace)
    replaceable_ = id_of(copy);
  co_return true;
}

template <class Medium>
task<void> place<Medium>::save(std::span<const std::byte> value, std::uint32_t version) {
  const turn mine(taken_);
  lease memory = memory_for(value.size());
  const copy_id sound = std::exchange(sound_, copy_id{});
  view seen = co_await look_at_both(value, memory);
  const int now = usable(seen);
  unsigned area = 0;
  std::uint64_t rank = saved_above;
  if (now >= 0) {
    sight& copy = seen.area[static_cast<unsigned>(now)];
    const bool ours = copy.it.version == version && copy.it.size == value.size();
    if (!ours && !copy.it.empty && id_of(copy) != replaceable_)
      vtr::raise<vtr::state_conflict>(error::other_version);
    if (copy.rank > last_rank_to_save_over)
      vtr::raise<vtr::malformed_data>(error::damaged);
    const bool confirmed = id_of(copy) == sound;
    if (!confirmed)
      co_await confirm(static_cast<unsigned>(now), memory, copy);
    if (ours && copy.same && (confirmed || !Medium::is_flash)) {
      sound_ = id_of(copy); // nothing to write
      co_return;
    }
    area = 1 - static_cast<unsigned>(now);
    rank = copy.rank + saved_above;
  }
  co_await write(area, value, version, rank, memory);
}

template <class Medium>
task<void> place<Medium>::claim(std::uint32_t version) {
  const turn mine(taken_);
  lease memory = memory_for(0);
  const copy_id sound = std::exchange(sound_, copy_id{});
  view seen;
  bool readable = false;
  try {
    seen = co_await look_at_both({}, memory);
    readable = true;
  } catch (const vtr::io_failure&) {
    // Taken for nothing: both areas are written, which cures a sector that cannot be read. A
    // device that is gone fails there again.
  }
  if (!readable)
    memory = memory_for(0); // the device kept the other one
  int now = seen.in_force();
  if (now >= 0 && seen.area[static_cast<unsigned>(now)].rank > last_rank_to_save_over)
    now = -1; // both areas are written, and the count starts again
  unsigned area = 0;
  std::uint64_t rank = saved_above;
  if (now >= 0) {
    sight& copy = seen.area[static_cast<unsigned>(now)];
    if (id_of(copy) != sound)
      co_await confirm(static_cast<unsigned>(now), memory, copy);
    area = 1 - static_cast<unsigned>(now);
    rank = copy.rank + saved_above;
  }
  // A copy in a later format would go on refusing this program; and with nothing in force the
  // other area may have a copy that does not show at this start.
  const unsigned copies = now < 0 || seen.area[1 - area].whose == owner::newer ? 2 : 1;
  for (unsigned i = 0; i < copies; ++i)
    co_await write(area ^ i, {}, version, rank + i * saved_above, memory);
}

} // namespace vtr::kept::detail
