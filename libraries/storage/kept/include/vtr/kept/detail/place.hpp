// The protocol of a kept value (decision 0245 items 2 to 6), over bytes: what a program's
// place holds, and how a new copy gets there while an old one stands.
//
// The rule that all of it serves: the last value whose save returned stands whole on the medium
// until a newer one does. So a save writes over an area only when the copy in the other one is
// known to outlast it.
// - Behind each copy is a mark, on a part of the medium that no cut in the copy reaches. It is
//   written once the copy is there to stay, so a mark that can be read proves that, even one
//   that is itself lost by the next start.
// - On blocks the newest whole copy is in force, with its mark or without. One without is of a
//   save that did not return, so the next copy goes over it, and the other one stays. Only when
//   the other one is not whole does the new copy go there: it was given up by a save that had
//   seen this mark. Nothing is written over to make it safe: a cut there would take the only
//   good copy, when the disk answers for a torn sector with a failure.
// - In flash a copy counts only with a mark, and can be half there: a mark that shows at one
//   start may not at the next. So the copy in force is confirmed by two more marks, each
//   `confirmed_above` over the last, before the other area is erased. A new copy starts
//   `saved_above` over the one in force. An area has places for the marks of three broken saves
//   in a row and of the one that ends: `least_marks`. tests/kept_search.py reads these numbers
//   here and tries them against cells that show anything they may hold.
// - The first save after a start writes a copy even of the value that is in force. In flash the
//   area that it erases may have marks of a broken save that do not show at this start, and
//   that outrank whatever confirms the value (kept_search.py --skip-same). On blocks the mark
//   that was read may be in the disk's cache only.
// - What the medium cannot read, asked twice, is a copy that is not whole, or no mark.
// - On blocks the mark behind a copy that is not whole says how it was lost. A cut tears it
//   before its mark is written, so the mark there is older than the copy in force. One that
//   ranks higher is of a finished save, and what load() gives is older. A new copy ranks above
//   it: with the same rank the same value would be the same bytes, and the old mark would
//   speak for a copy that is not on the medium yet.
// - In flash the marks behind such a copy say the same. A cut leaves none that ranks higher: a
//   copy is whole before its first mark is written, and an area is erased only when the copy in
//   force outranks the marks in it. The copy's size may be wrong now, so they are looked for at
//   each place where a mark can begin.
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
  bool whole = false;      // the copy is complete, and on flash a mark says so: `it` holds
  bool same = false;       // its value is the wanted one
  bool unreadable = false; // the medium failed to read the copy
  head it;
  std::uint64_t rank = 0;      // of the copy, or of its highest mark
  std::uint32_t last_mark = 0; // flash: the last place for a mark that is not blank, from 1
  std::uint64_t left_mark = 0; // when not whole: the highest rank of a mark behind it, or 0
  bool finished = false;       // when not whole: its save may have returned, if it was the newest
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
  [[nodiscard]] bool unreadable() const noexcept {
    return area[0].unreadable || area[1].unreadable;
  }
  // Whether a copy is lost that may be of a later finished save than the one in force.
  [[nodiscard]] bool may_be_older() const noexcept {
    const int now = in_force();
    const std::uint64_t rank = now < 0 ? 0 : area[static_cast<unsigned>(now)].rank;
    return std::ranges::any_of(
        area, [&](const sight& a) { return !a.whole && (a.finished || a.left_mark > rank); });
  }
  // What a new copy ranks above, with `now` in force or none (-1). A mark that nothing can
  // follow does not count: no new copy will have its rank.
  [[nodiscard]] std::uint64_t rank_below(int now) const noexcept {
    std::uint64_t rank = now < 0 ? 0 : area[static_cast<unsigned>(now)].rank;
    for (const sight& a : area)
      if (a.left_mark <= last_rank_to_save_over)
        rank = std::max(rank, a.left_mark);
    return rank;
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
  // Whether the last load() may have given an older value than the last finished save's.
  [[nodiscard]] bool may_be_older() const noexcept { return older_; }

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
  // Flash: from one mark to the next. A cut in one damages neither another one nor the copy.
  [[nodiscard]] std::uint32_t mark_step() const noexcept {
    return static_cast<std::uint32_t>(
        round_up(std::max<std::uint32_t>(mark_bytes, medium_.page()), unit()));
  }
  // What is written of it.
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
  // Where the copy's own mark is, the one that is written with it.
  [[nodiscard]] std::uint64_t first_mark(std::uint32_t size) const noexcept {
    if constexpr (Medium::is_flash)
      return behind(size);
    else
      return medium_.copy_bytes();
  }
  [[nodiscard]] std::uint32_t mark_places(std::uint32_t size) const noexcept {
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>((medium_.area_bytes() - behind(size)) / mark_step(), most_marks));
  }
  [[nodiscard]] std::uint32_t unit() const noexcept { return medium_.unit(); }
  // Whether an area holds a value of `size` bytes with its marks.
  [[nodiscard]] bool holds(std::uint64_t size) const noexcept {
    std::uint64_t room = medium_.area_bytes();
    if constexpr (Medium::is_flash)
      room -= std::min<std::uint64_t>(room, std::uint64_t{least_marks} * mark_step());
    else
      room = medium_.copy_bytes();
    return size <= room && behind(static_cast<std::uint32_t>(size)) <= room;
  }
  // The memory for a call with a value of `size` bytes. Throws when the place cannot be used on
  // this device, or not for that value.
  [[nodiscard]] lease memory_for(std::size_t size) const {
    if (const std::optional<error> why = medium_.refusal())
      vtr::raise<vtr::invalid_argument>(*why);
    if (size > 0xffffffff - 2 * head_bytes || !holds(size))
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
  // The same; false when the medium cannot read them, asked twice. A device that fails
  // otherwise, one that is gone or does not answer among them, throws as in read().
  task<bool> can_read(unsigned area, std::uint64_t from, std::uint64_t bytes, lease& into);
  task<void> look(unsigned area, std::span<const std::byte> wanted, lease& memory, sight& out);
  task<void> look_at_marks(unsigned area, lease& memory, sight& out);
  // The marks behind a copy that is not whole, whose size nothing says.
  [[gnu::noinline]] task<void> look_for_left_marks(unsigned area, lease& memory, sight& out);
  task<bool> is_blank(lease& memory);
  // Both areas, compared with `wanted`.
  task<void> look_at_both(std::span<const std::byte> wanted, lease& memory, view& seen);
  // The same for a program that has not claimed the place: a chip as it was made will do.
  task<void> look_for_ours(std::span<const std::byte> wanted, lease& memory, view& seen);
  // Throws when a program may not use what it sees, and says why. The area in force, or -1.
  static int usable(const view& seen);

  // --- writing ----------------------------------------------------------------------------
  // The area for a new copy while the one in `now` is in force, which outlasts the writing. In
  // flash that one is confirmed first, unless it is the `sound` one, and its rank goes up.
  task<unsigned> area_beside(unsigned now, copy_id sound, view& seen, lease& memory);
  task<void> confirm(unsigned area, lease& memory, sight& copy);
  // A new copy in `area`, which is given up for it.
  task<void> write(unsigned area, std::span<const std::byte> value, std::uint32_t version,
                   std::uint64_t rank, lease& memory);

  Medium medium_;
  name_field name_;
  copy_id sound_;       // the copy that was saved, and nothing has failed since
  copy_id replaceable_; // one of another version that load_as() has read
  bool taken_ = false;
  bool older_ = false; // may_be_older()
};

// --- reading --------------------------------------------------------------------------------

template <class Medium>
task<bool> place<Medium>::can_read(unsigned area, std::uint64_t from, std::uint64_t bytes,
                                   lease& into) {
  const std::uint32_t all = into.capacity();
  for (int tries = 0; tries < 2; ++tries) {
    bool failed = false;
    try {
      co_await read(area, from, bytes, into);
    } catch (const vtr::io_failure& e) {
      if (!e.is(errc::io_failure))
        throw;
      failed = true;
    }
    if (!failed)
      co_return true;
    into = take_pages(all); // the device kept the other one
  }
  co_return false;
}

template <class Medium>
task<void> place<Medium>::look_at_marks(unsigned area, lease& memory, sight& out) {
  // All of the places: one that reads as erased may have a broken mark, and a whole one behind it.
  for (std::uint32_t i = 0; i < mark_places(out.it.size); ++i) {
    const std::uint64_t at = behind(out.it.size) + std::uint64_t{i} * mark_step();
    const bool readable = co_await can_read(area, at, mark_size(), memory);
    if (!readable) {
      out.last_mark = i + 1; // a broken one
      continue;
    }
    const std::span<const std::byte> bytes = memory.bytes();
    if (std::ranges::any_of(bytes, [](std::byte b) { return b != std::byte{0xff}; }))
      out.last_mark = i + 1;
    const std::optional<mark> found = parse_mark(bytes);
    if (found && found->check == out.it.check)
      out.rank = std::max(out.rank, found->rank);
  }
}

template <class Medium>
task<void> place<Medium>::look_for_left_marks(unsigned area, lease& memory, sight& out) {
  std::uint64_t at = 0, end = medium_.area_bytes();
  std::uint32_t step = mark_size();
  if constexpr (Medium::is_flash) {
    step = mark_step();
  } else { // there is one, and its place is fixed
    at = medium_.copy_bytes();
    end = at + step;
  }
  // As many whole steps at once as the memory has.
  const std::uint64_t piece = memory.capacity() / step * step;
  for (; at < end; at += piece) {
    const bool readable = co_await can_read(area, at, std::min(piece, end - at), memory);
    if (!readable) {
      out.finished = true;
      continue;
    }
    const std::span<const std::byte> seen = memory.bytes();
    for (std::size_t from = 0; from + mark_bytes <= seen.size(); from += step)
      out.left_mark =
          std::max(out.left_mark, parse_mark(seen.subspan(from)).value_or(mark{}).rank);
  }
}

template <class Medium>
task<void> place<Medium>::look(unsigned area, std::span<const std::byte> wanted, lease& memory,
                               sight& out) {
  const std::uint64_t first = head_bytes + wanted.size();
  out.unreadable = true; // until all of it was read
  bool readable = co_await can_read(area, 0, first, memory);
  if (!readable)
    co_return;
  out.unreadable = false;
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
    readable = co_await can_read(area, at, piece, memory);
    if (!readable) {
      out.unreadable = true;
      co_return;
    }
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
task<void> place<Medium>::look_at_both(std::span<const std::byte> wanted, lease& memory,
                                       view& seen) {
  for (unsigned area = 0; area < 2; ++area) {
    sight& copy = seen.area[area];
    co_await look(area, wanted, memory, copy);
    if constexpr (Medium::is_flash)
      copy.finished = copy.unreadable; // its marks may be on the same page
    if (!copy.whole)
      co_await look_for_left_marks(area, memory, copy);
  }
}

template <class Medium>
task<void> place<Medium>::look_for_ours(std::span<const std::byte> wanted, lease& memory,
                                        view& seen) {
  co_await look_at_both(wanted, memory, seen);
  if constexpr (Medium::is_flash)
    if (!seen.any(owner::us) && !seen.any(owner::other_format) && !seen.unreadable())
      seen.blank = co_await is_blank(memory);
}

template <class Medium>
int place<Medium>::usable(const view& seen) {
  if (seen.any(owner::other_format))
    vtr::raise<vtr::state_conflict>(error::other_version);
  // Another program's whole copy beside one of ours: its place overlaps this one.
  if (seen.any(owner::other))
    vtr::raise<vtr::state_conflict>(error::foreign);
  const int now = seen.in_force();
  if (now >= 0)
    return now;
  if (seen.unreadable())
    vtr::raise<vtr::io_failure>(errc::io_failure);
  if (!seen.any(owner::us) && !seen.blank)
    vtr::raise<vtr::state_conflict>(error::foreign);
  // One broken copy alone is a first save that did not end. Two mean that there was a value.
  if (seen.area[0].whose == owner::us && seen.area[1].whose == owner::us)
    vtr::raise<vtr::malformed_data>(error::damaged);
  return -1;
}

// --- writing --------------------------------------------------------------------------------

template <class Medium>
task<unsigned> place<Medium>::area_beside(unsigned now, copy_id sound, view& seen, lease& memory) {
  sight& copy = seen.area[now];
  const unsigned other = 1 - now;
  if (id_of(copy) == sound)
    co_return other;
  if constexpr (Medium::is_flash) {
    co_await confirm(now, memory, copy);
    co_return other;
  } else {
    // The other one was given up already, by a save that had seen this copy's mark.
    if (!seen.area[other].whole)
      co_return other;
    const bool readable = co_await can_read(now, first_mark(copy.it.size), mark_size(), memory);
    if (!readable)
      co_return now;
    const std::optional<mark> found = parse_mark(memory.bytes());
    const bool marked = found && found->check == copy.it.check && found->rank == copy.rank;
    co_return marked ? other : now;
  }
}

template <class Medium>
task<void> place<Medium>::confirm(unsigned area, lease& memory, sight& copy) {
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
}

template <class Medium>
task<void> place<Medium>::write(unsigned area, std::span<const std::byte> value,
                                std::uint32_t version, std::uint64_t rank, lease& memory) {
  constexpr std::byte unused = Medium::is_flash ? std::byte{0xff} : std::byte{0};
  const auto size = static_cast<std::uint32_t>(value.size());
  if constexpr (Medium::is_flash)
    co_await medium_.erase(area);
  memory.clear();
  const std::span<std::byte> bytes = memory.append(static_cast<std::uint32_t>(behind(size)));
  std::ranges::fill(bytes, unused);
  const std::uint32_t check = write_copy(
      bytes, {.size = size, .rank = rank, .version = version, .empty = size == 0}, name_, value);
  std::uint64_t at = 0;
  for (const bool copy : {true, false}) { // the copy, and once it is there to stay, its mark
    co_await medium_.write(area, at, memory);
    if constexpr (!Medium::is_flash)
      co_await medium_.flush();
    if (copy) {
      at = first_mark(size);
      memory.clear();
      const std::span<std::byte> behind_it = memory.append(mark_size());
      std::ranges::fill(behind_it, unused);
      write_mark(behind_it, {.check = check, .rank = rank});
    }
  }
  if constexpr (Medium::is_flash) {
    // The chip has said that it succeeded, not that the cells hold it.
    sight written;
    co_await look(area, value, memory, written);
    if (!written.whole || !written.same || written.rank != rank)
      vtr::raise<vtr::io_failure>(errc::io_failure);
  }
  sound_ = {rank, check};
}

// --- the calls ------------------------------------------------------------------------------

template <class Medium>
task<bool> place<Medium>::load(std::span<std::byte> out, std::uint32_t version, bool to_replace) {
  const turn mine(taken_);
  lease memory = memory_for(out.size());
  older_ = false;
  view seen;
  co_await look_for_ours(out, memory, seen);
  const int now = usable(seen);
  older_ = seen.may_be_older();
  if (now < 0 || seen.area[static_cast<unsigned>(now)].it.empty)
    co_return false;
  const sight& copy = seen.area[static_cast<unsigned>(now)];
  if (copy.it.version != version || copy.it.size != out.size())
    vtr::raise<vtr::state_conflict>(error::other_version);
  const std::size_t all = head_bytes + out.size();
  // Again: a device that went away between the two copies fails here, and gives no old value.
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
  view seen;
  co_await look_for_ours(value, memory, seen);
  const int now = usable(seen);
  unsigned area = 0;
  if (now >= 0) {
    sight& copy = seen.area[static_cast<unsigned>(now)];
    const bool ours = copy.it.version == version && copy.it.size == value.size();
    if (!ours && !copy.it.empty && id_of(copy) != replaceable_)
      vtr::raise<vtr::state_conflict>(error::other_version);
    if (copy.rank > last_rank_to_save_over)
      vtr::raise<vtr::malformed_data>(error::damaged);
    // With a copy that cannot be read there is something to write: that cures it.
    if (ours && copy.same && id_of(copy) == sound && !seen.unreadable()) {
      sound_ = sound;
      co_return;
    }
    area = co_await area_beside(static_cast<unsigned>(now), sound, seen, memory);
  }
  const std::uint64_t rank = seen.rank_below(now) + saved_above;
  if constexpr (!Medium::is_flash) {
    // A place that begins 4096 bytes beside this one has its copies where the marks are here.
    const bool readable = co_await can_read(area, medium_.copy_bytes(), unit(), memory);
    if (readable && parse_head(memory.bytes(), name_).whose != owner::stranger)
      vtr::raise<vtr::state_conflict>(error::foreign);
  }
  co_await write(area, value, version, rank, memory);
}

template <class Medium>
task<void> place<Medium>::claim(std::uint32_t version) {
  const turn mine(taken_);
  lease memory = memory_for(0);
  const copy_id sound = std::exchange(sound_, copy_id{});
  view seen;
  co_await look_at_both({}, memory, seen); // what cannot be read is written, which cures it
  int now = seen.in_force();
  if (now >= 0 && seen.area[static_cast<unsigned>(now)].rank > last_rank_to_save_over)
    now = -1; // both areas are written, and the count starts again
  unsigned area = 0;
  if (now >= 0)
    area = co_await area_beside(static_cast<unsigned>(now), sound, seen, memory);
  const std::uint64_t rank = seen.rank_below(now) + saved_above;
  // A copy in another format would go on refusing this program, and so would a neighbour's
  // where a mark is on blocks. With nothing in force the other area may have a copy that does
  // not show at this start. In flash each one is an erase, so it is done when it has to be.
  const bool both = !Medium::is_flash || now < 0 || seen.any(owner::other_format);
  const unsigned copies = both ? 2 : 1;
  for (unsigned i = 0; i < copies; ++i)
    co_await write(area ^ i, {}, version, rank + i * saved_above, memory);
}

} // namespace vtr::kept::detail
