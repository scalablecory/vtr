// A flash device in memory, for testing what is written over a flash::device: it keeps
// the contract's promises and no more, and takes away what the contract does not promise.
//
// - A range that is unspecified (vtr/flash/flash.hpp) reads differently each time: each
//   program unit is, at random, what a part-done operation could have left, all ones, or
//   noise. memory_config::unspecified can hold that value until the next start, and with
//   memory_config::unspecified_fails some of them cannot be read.
// - cut_at(step) cuts the power. Each piece of a program (a page) or of an erase (one
//   erase unit) is two steps: 2n is while piece n runs, 2n + 1 is after it, before its
//   caller hears of it. After the last piece of an operation that second step leaves the
//   work done and durable though the caller never learns so. While the power is off every
//   operation throws io_failure (not_connected); power_on() turns it back on.
// - Mistakes that a part would let pass are counted in stats(): a unit programmed without
//   an erase before it (it becomes unspecified), and operations in flight together that
//   the contract forbids.
// - fail_next() and stick() are a part that fails and one that stays busy.
//
// The storage is the caller's: the bytes, and one state per program unit. A state that is
// zero is unspecified, as a part's contents are before the first erase, so a zeroed array
// is a new part; the two spans together are what survives, so a device made over them
// again sees what the last one left.
//
// The bodies are in detail/memory_device_impl.hpp.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/intrusive.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/flash/flash.hpp>
#include <vtr/flash/turn.hpp>
#include <vtr/io/block.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::flash {

// What a program unit holds.
enum class unit_state : std::uint8_t { unspecified, erased, programmed };

// How far a power cut during a program reaches (decision 0218 item 5): the operation's own
// range, or every unit of the page the part was programming as well. An erase's range is
// whole erase units already.
enum class cut_damage : std::uint8_t { own_range, whole_page };

// When an unspecified unit takes another value: at each read, or at each power_on() and not
// between. The second finds what the first hides: a program that reads its data several times
// to see whether it is sound is told the same each time, until the next start.
enum class unspecified_reads : std::uint8_t { vary, settle_at_start };

// What the device in memory is like: its units, its times and how far a cut reaches.
struct memory_config {
  std::uint32_t program_unit = 1; // bytes, a power of two
  std::uint32_t erase_unit = 4096;
  std::uint32_t page = 256;   // bytes one piece of a program covers: program_unit to erase_unit
  time::duration read_time{}; // for each read, whatever its size
  time::duration page_time = time::microseconds(400);
  time::duration erase_time = time::milliseconds(45); // for each erase unit
  time::duration busy_limit = time::seconds(1);       // how long an operation waits when stuck
  cut_damage damage = cut_damage::own_range;
  unspecified_reads unspecified = unspecified_reads::vary;
  // Whether an unspecified unit can also make a read fail, with io_failure: a part that checks
  // its cells does that. Then half of them do, chosen anew when `unspecified` says.
  bool unspecified_fails = false;
  bool read_only = false;
  std::uint64_t seed = 1; // of what unspecified units read as

  [[nodiscard]] constexpr bool valid() const noexcept {
    return std::has_single_bit(program_unit) && std::has_single_bit(erase_unit) &&
           std::has_single_bit(page) && program_unit <= page && page <= erase_unit &&
           busy_limit > time::duration{};
  }
};

// Counts since the device was made: its work, its users' mistakes, and the faults asked of
// it that happened.
struct memory_stats {
  std::uint64_t reads = 0, programs = 0, erases = 0; // operations that completed
  std::uint64_t pages = 0, units_erased = 0;         // pieces done
  std::uint64_t unerased_programs = 0;  // units programmed that were not erased: a user's mistake
  std::uint64_t forbidden_overlaps = 0; // pairs in flight that touch the same bytes: likewise
  std::uint64_t cuts = 0, timeouts = 0;
};

// See the header comment. It must outlive its operations.
class memory_device {
public:
  // `media`: the bytes, whole erase units; `units`: media.size() / program_unit states.
  // Both must outlive the device. Throws: `invalid_argument` when the configuration is not
  // valid() or the spans do not fit it.
  memory_device(exec::executor& ex, std::span<std::byte> media, std::span<unit_state> units,
                memory_config config = {});
  memory_device(const memory_device&) = delete;
  memory_device& operator=(const memory_device&) = delete;

  [[nodiscard]] flash::geometry geometry() const noexcept {
    return {media_.size(), config_.program_unit, config_.erase_unit,
            config_.damage == cut_damage::whole_page ? config_.page : 0};
  }
  // flash::device's operations, values and throws. Each is one coroutine frame.
  task<io::completion<std::size_t>> read(std::uint64_t offset, std::uint32_t bytes, vtr::lease into,
                                         io::cancel_token token = {});
  task<io::completion<std::size_t>> program(std::uint64_t offset, vtr::lease data,
                                            io::cancel_token token = {});
  task<io::outcome<void>> erase(std::uint64_t offset, std::uint64_t bytes,
                                io::cancel_token token = {});

  // --- the test's side ---
  // Cuts the power at step `step` from now (the header comment).
  void cut_at(std::uint64_t step) noexcept { cut_in_ = step; }
  [[nodiscard]] bool powered() const noexcept { return powered_; }
  // Also forgets a cut that has not happened. Call it once the operations have ended.
  void power_on() noexcept {
    powered_ = true;
    ++starts_;
    cut_in_.reset();
  }
  // The next piece fails: its operation throws io_failure (io_failure).
  void fail_next() noexcept { fail_next_ = true; }
  // The part stays busy: the next piece never ends. Its operation throws io_failure
  // (timed_out) after busy_limit, and those after it at once, until unstick().
  void stick() noexcept { stuck_ = true; }
  void unstick() noexcept { stuck_ = busy_ = false; }
  [[nodiscard]] unit_state state_of(std::uint64_t offset) const noexcept {
    return units_[static_cast<std::size_t>(offset / config_.program_unit)];
  }
  [[nodiscard]] const memory_stats& stats() const noexcept { return stats_; }

private:
  enum class access : std::uint8_t { read, program, erase };
  // An operation in flight, in its frame: found by the ones it overlaps, and, when it is
  // destroyed after its first piece began and before finish(), its range is unspecified.
  struct operation : list_hook {
    operation(memory_device& dev, access what, std::uint64_t at, std::uint64_t n) noexcept;
    operation(const operation&) = delete;
    ~operation();
    void begin() noexcept { begun_ = kind != access::read; }
    void finish() noexcept { begun_ = false; }

    memory_device& device;
    access kind;
    std::uint64_t offset, bytes;

  private:
    bool begun_ = false; // the range has changed, and not completely
  };
  // Why a piece cannot start (power off, still stuck, read-only), if it cannot.
  [[nodiscard]] std::optional<io::error> refusal(access kind) const noexcept;
  // How a piece that ran for its time ended, a cut while it ran included.
  std::optional<io::error> piece_end(bool changes_media) noexcept;
  // Counts one step; true when the power goes off at it.
  bool step() noexcept;
  void mark(std::uint64_t offset, std::uint64_t bytes, unit_state s) noexcept;
  void program_page(std::uint64_t offset, std::span<const std::byte> data) noexcept;
  void copy_out(std::uint64_t offset, std::span<std::byte> out) noexcept;
  // What the unspecified byte at `offset` reads as since the last start: settle_at_start.
  [[nodiscard]] std::byte settled(std::uint64_t offset) const noexcept;
  // Whether this read fails for one of its units: unspecified_fails.
  [[nodiscard]] bool unreadable(std::uint64_t offset, std::uint32_t bytes) noexcept;

  exec::executor* ex_;
  std::span<std::byte> media_;
  std::span<unit_state> units_;
  memory_config config_;
  sync::semaphore turns_;
  intrusive_list<operation> operations_;
  random::seeded_source noise_;
  std::optional<std::uint64_t> cut_in_; // steps left before the cut
  std::uint64_t starts_ = 0;            // power_on() calls
  bool powered_ = true, fail_next_ = false;
  bool stuck_ = false; // no piece ends: stick()
  bool busy_ = false;  // an operation has waited busy_limit for one; only with stuck_
  memory_stats stats_;
};

} // namespace vtr::flash

#include <vtr/flash/detail/memory_device_impl.hpp> // IWYU pragma: export
