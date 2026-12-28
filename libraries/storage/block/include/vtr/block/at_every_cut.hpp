// Tries a program that writes to a disk against a power cut at each of its writes:
//
//   const auto tried = block::at_every_cut(
//       old_system, [&](auto& disk) { return install(disk, new_system); },
//       [&](auto& disk, bool was_done) { return starts_as_one_of_both(disk, was_done); });
//   return tried.ok() ? 0 : 1;
//
// `before` is what the disk holds at first. `write` is the program: it gets the disk and returns a
// task. `look` is called when the power is back, and returns a task<bool>: whether what the disk
// holds now is right. `was_done`: the program had come to its end before the power went, so all
// that it promises has to be there. (A `look` that takes the disk alone does as well.)
//
// It runs the program once to count its writes. Then it cuts the power within each of them, and
// once more right after the program's end, each time on a new disk and `tries` times with other
// damage. So the program does the same in each run: one that keeps something between two of them
// and then writes less was not tried, and ok() says no.
//
// A failure is what the program throws. One that returns its failures needs a task<void> around it
// that throws, or nobody would see that it did nothing.
//
// **What a cut does.** Of the writes that no flush had made safe when the power went, each one is
// kept, lost or torn, whichever came first: a later one can be there and an earlier one not, and
// where two went to one block either can be the last. (Of two that were on their way to one block
// at the same time the first is kept.) The write on its way is one of them. A torn
// write leaves each of its blocks old, new or a part of both, at any byte. A flush that has
// returned has made all writes before it safe. That is the whole of what decision 0051 lets a disk
// do.
//
// **What is not tried.** Which of these happens is drawn at random, `tries` times for each cut (the
// same ones in each run of the test), and there are far more: with ten writes that were not
// flushed, 3^10 before any is torn. The first try of each cut is not drawn: it loses all of them,
// which is what finds a flush that is not there. And no request fails without a cut, and `look`
// runs without a second cut: simulated_disk.hpp has both for a test of your own. A block that was
// torn can be read, unless cut_options::unreadable_sector says that it cannot, as on many a drive.
// A mistake that needs one arrangement out of thousands needs more tries.
//
// The program may write by any number of requests at the same time. It waits for the disk alone: a
// clock or another device has nobody here who moves it. One that goes on asking the disk when its
// power is gone is ended, as the lost power ends it on a real one.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/block/memory_device.hpp>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>

namespace vtr::block {

// How at_every_cut() tries: `disk` is what the simulated disks are made of.
struct cut_options {
  unsigned tries = 100; // of each cut, with other damage; at least 1
  memory_options disk{};
  // Not 0: a block that a cut tears cannot be read until it is written, and neither can the other
  // blocks of its sector, which has so many (8 for blocks of 512 bytes on a sector of 4096).
  std::uint32_t unreadable_sector = 0;
};

// One cut, to have it again: disk.cut_power_after_writes(at_write, damage), or, with at_write 0,
// disk.power_cut(damage) after the program's end; before the program,
// disk.torn_blocks_fail(unreadable_sector) if that was not 0.
struct one_cut {
  std::uint64_t at_write = 0;
  power_faults damage{};
};

// What at_every_cut() has seen.
struct [[nodiscard]] cut_report {
  std::uint64_t writes = 0; // of the program, in the run without a cut
  std::uint64_t cuts = 0;   // tried, those after its end among them
  std::uint64_t wrong = 0;  // of these, those after which `look` said no
  std::uint64_t missed = 0; // of these, those within a write that the program did not come to
  one_cut first_wrong{};    // the first of the wrong ones

  // The disk was right after every cut, and the program wrote as much each time, and not nothing.
  [[nodiscard]] bool ok() const noexcept { return wrong == 0 && missed == 0 && writes != 0; }
};

namespace detail {

// What at_every_cut() takes for `write`: its failures are thrown.
template <class Write>
concept cut_program = requires(Write& write, simulated_disk& disk) {
  { write(disk) } -> std::same_as<task<void>>;
};

// The requests to a disk without power after which a program is ended.
inline constexpr std::uint64_t most_after_cut = 1000;

// Lets the disk answer until the task is done, or goes on without power. It is not inlined for the
// reason that exec/run.hpp gives for its loops.
template <class T>
[[gnu::noinline]] void run_to_end(simulated_disk& disk, task<T>& work) noexcept {
  work.handle().resume();
  while (!work.done() && (disk.powered() || disk.stats().failed_off < most_after_cut))
    if (!disk.poll())
      vtr::panic("block::at_every_cut: the task waits, and not for the disk");
}

template <class Look>
task<bool> look_at(Look& look, simulated_disk& disk, bool was_done) {
  if constexpr (std::invocable<Look&, simulated_disk&, bool>)
    return look(disk, was_done);
  else
    return look(disk);
}

// The damage of a try: the first one loses all, and each other one has a seed of its own.
constexpr power_faults damage_of(std::uint64_t cut, unsigned attempt) noexcept {
  if (attempt == 0)
    return lose_every_unflushed_write;
  fault_rng numbers{(cut << 32) + attempt};
  return {.seed = numbers.next()};
}

} // namespace detail

// See the top of this file. It panics when one of the tasks waits for something else than the disk.
// Throws: what `write` throws when the power had not gone, what `look` throws, both unchanged;
// `invalid_argument` for a `before` that is no whole number of blocks, or no tries; std::bad_alloc.
template <class Write, class Look>
cut_report at_every_cut(std::span<const std::byte> before, Write write, Look look,
                        const cut_options& how = {}) {
  static_assert(detail::cut_program<Write>,
                "at_every_cut: `write` takes the disk and returns a vtr::task<void>, which throws "
                "its failures: one that it returns would be seen by nobody");
  if (how.tries == 0)
    raise<invalid_argument>();
  cut_report seen;
  // Cut number 0 is the one after the end, and the first run also counts the writes.
  for (std::uint64_t cut = 0; cut <= seen.writes; ++cut)
    for (unsigned attempt = 0; attempt < how.tries; ++attempt) {
      const power_faults damage = detail::damage_of(cut, attempt);
      simulated_disk disk(before, how.disk);
      if (how.unreadable_sector != 0)
        disk.torn_blocks_fail(how.unreadable_sector);
      if (cut != 0)
        disk.cut_power_after_writes(cut, damage);
      {
        auto work = write(disk);
        detail::run_to_end(disk, work);
        if (disk.stats().power_cuts == 0)
          work.handle().promise().rethrow_failure();
      }
      if (cut == 0 && attempt == 0)
        seen.writes = disk.stats().writes;
      // Whether the power is still there, and not whether the program threw: one that catches what
      // a dead disk throws comes to its end as well, and has promised nothing by it.
      const bool was_done = disk.stats().power_cuts == 0;
      if (was_done) {
        disk.power_cut(damage);
        seen.missed += cut != 0;
      }
      disk.power_on();
      ++seen.cuts;
      auto looking = detail::look_at(look, disk, was_done);
      detail::run_to_end(disk, looking);
      looking.handle().promise().rethrow_failure();
      if (!looking.handle().promise().take() && seen.wrong++ == 0)
        seen.first_wrong = {.at_write = was_done ? 0 : cut, .damage = damage};
    }
  return seen;
}

} // namespace vtr::block
