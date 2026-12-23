// Operation slots for completion-based backends (decision 0011).
//
// A backend that hands buffers to an external agent (a kernel, a device, the simulator)
// keeps each in-flight operation in a slot that it owns, not in the caller's coroutine
// frame. The slot holds the buffer until the terminal completion arrives, even if the
// awaiting coroutine is destroyed first (the operation is then "abandoned"). Completions
// are matched by (index, generation): a completion for a slot that has since been freed
// and reused is recognised as stale and ignored.
//
// Life of a slot: free -> pending (submitted) -> completed (result stored, waiter resumed)
// -> free (awaiter took the result). Or: pending -> abandoned (awaiter destroyed) -> free
// (terminal completion arrived; buffer released then). Or, for an operation whose result
// comes before the backend is done with the buffer (a zero-copy send: its completion,
// then the notification): pending -> completed and retained (complete_retained: the
// waiter resumes with the result, the buffer stays) -> abandoned when the awaiter is done
// (finish_slot) -> free at the terminal completion. A multishot operation (one request
// that completes several times: io_uring's multishot accept) stays pending across its
// completions but the last (more(): each resumes the waiter registered then, if any), and
// the last is terminal as any operation's.
//
// Two tables share these transitions (op_table_base): op_table<Payload, N>, N slots inside
// the table, for a device's hardware queue of fixed depth; and growing_op_table
// (growing_op_table.hpp), slots in chunks taken from a page source as operations need them
// (decision 0124 item 1), for a backend whose operations the load sets (io_uring, the
// simulator).
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::io {

struct op_id {
  std::uint32_t index = 0;
  std::uint32_t generation = 0;
  [[nodiscard]] constexpr std::uint64_t pack() const noexcept {
    return (std::uint64_t{generation} << 32) | index;
  }
  static constexpr op_id unpack(std::uint64_t v) noexcept {
    return {static_cast<std::uint32_t>(v), static_cast<std::uint32_t>(v >> 32)};
  }
};

enum class slot_state : std::uint8_t { free, pending, completed, abandoned };

template <class Payload>
struct op_slot {
  std::uint32_t generation = 1;
  slot_state state = slot_state::free;
  std::coroutine_handle<> waiter{};
  std::int64_t result = 0; // backend-defined raw result
  std::uint32_t flags = 0; // backend-defined completion flags
  bool retained = false;   // completed, but the backend still uses the buffer (see top)
  vtr::lease buffer;
  Payload payload{};
  std::uint32_t next_free = 0;
};

struct op_table_stats {
  std::size_t submitted = 0;
  std::size_t completed = 0;
  std::size_t abandoned = 0;
  std::size_t stale_completions = 0;
  std::size_t exhausted = 0; // allocate()'s refusals: every slot taken, or no memory
};

namespace detail {
// The slot transitions of the header comment, over the slots of `Table`, which provides
//   Slot* find(std::uint32_t index) noexcept; // the slot numbered `index`, if held, else null
//   void unlink(Slot&) noexcept;              // the freed slot goes back on its free list
template <class Table, class Slot>
class op_table_base {
public:
  using slot = Slot;

  op_table_base() noexcept = default;
  op_table_base(const op_table_base&) = delete;
  op_table_base& operator=(const op_table_base&) = delete;

  // The slot for `id` if it is still the same operation, else nullptr (stale).
  [[nodiscard]] slot* lookup(op_id id) noexcept {
    slot* s = self().find(id.index);
    if (s == nullptr || s->generation != id.generation || s->state == slot_state::free)
      return nullptr;
    return s;
  }

  // Records a terminal completion. Returns the waiter to resume (null when the operation
  // was abandoned or the completion is stale; in those cases the slot is already handled).
  std::coroutine_handle<> complete(op_id id, std::int64_t result,
                                   std::uint32_t flags = 0) noexcept {
    slot* s = lookup(id);
    if (s && s->state == slot_state::completed && s->retained) {
      s->retained = false; // the awaiter has not run yet: finish_slot frees it all
      ++stats_.completed;
      return {};
    }
    if (!s || s->state == slot_state::completed) {
      ++stats_.stale_completions;
      return {};
    }
    ++stats_.completed;
    if (s->state == slot_state::abandoned) {
      s->buffer.reset(); // terminal: the buffer may now be reused
      release(*s);
      return {};
    }
    s->state = slot_state::completed;
    s->result = result;
    s->flags = flags;
    return s->waiter;
  }

  // A completion of a multishot operation that is not its last (the backend posts more
  // under the same id): the slot stays pending, its buffer and payload as they are. Returns
  // the waiter to resume, taking it from the slot (the next completion resumes only a waiter
  // registered again); null when none waits, the operation was abandoned (its owner's hook
  // handled the completion), or the completion is stale (counted).
  std::coroutine_handle<> more(op_id id) noexcept {
    slot* s = lookup(id);
    if (!s) {
      ++stats_.stale_completions;
      return {};
    }
    if (s->state != slot_state::pending)
      return {};
    return std::exchange(s->waiter, {});
  }

  // The operation's result, before its terminal completion: the waiter to resume (null if
  // abandoned, or stale). The buffer stays in the slot, which the terminal completion
  // (complete()) frees after the awaiter is done.
  std::coroutine_handle<> complete_retained(op_id id, std::int64_t result,
                                            std::uint32_t flags = 0) noexcept {
    slot* s = lookup(id);
    if (!s || s->state != slot_state::pending)
      return {}; // abandoned: the terminal completion frees it; or stale
    s->state = slot_state::completed;
    s->retained = true;
    s->result = result;
    s->flags = flags;
    return s->waiter;
  }

  // The awaiter is done with a completed slot (it took the result, or was destroyed): free
  // it with its buffer, or, while the backend retains the buffer, keep both until the
  // terminal completion.
  void finish_slot(slot& s) noexcept {
    VTR_ASSERT(s.state == slot_state::completed);
    s.waiter = {};
    if (s.retained) {
      s.state = slot_state::abandoned;
      return;
    }
    s.buffer.reset();
    release(s);
  }

  // The awaiter is gone; keep the slot (and its buffer) until the terminal completion.
  void abandon(slot& s) noexcept {
    VTR_ASSERT(s.state == slot_state::pending);
    s.state = slot_state::abandoned;
    s.waiter = {};
    ++stats_.abandoned;
  }

  // Returns a slot to the free list. Its buffer must already have been moved out or reset.
  void release(slot& s) noexcept {
    VTR_ASSERT(s.state != slot_state::free);
    VTR_ASSERT(s.buffer.empty());
    s.state = slot_state::free;
    s.retained = false;
    s.payload = decltype(s.payload){};
    if (++s.generation == 0)
      s.generation = 1;
    --in_use_;
    self().unlink(s);
  }

  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }
  [[nodiscard]] const op_table_stats& stats() const noexcept { return stats_; }

protected:
  // A free slot `s` (the derived table took it off its free list) as pending.
  slot* take(slot& s) noexcept {
    VTR_ASSERT(s.state == slot_state::free);
    s.state = slot_state::pending;
    s.result = 0;
    s.flags = 0;
    s.retained = false;
    s.waiter = {};
    ++in_use_;
    ++stats_.submitted;
    return &s;
  }
  slot* refuse() noexcept {
    ++stats_.exhausted;
    return nullptr;
  }

private:
  Table& self() noexcept { return static_cast<Table&>(*this); }

  std::size_t in_use_ = 0;
  op_table_stats stats_{};
};
} // namespace detail

// N slots inside the table: a device's queue of fixed depth.
template <class Payload, std::size_t N>
class op_table : public detail::op_table_base<op_table<Payload, N>, op_slot<Payload>> {
  static_assert(N > 0 && N < 0xffffffffu);
  using base = detail::op_table_base<op_table<Payload, N>, op_slot<Payload>>;
  friend base;

public:
  using slot = op_slot<Payload>;

  op_table() noexcept {
    for (std::uint32_t i = 0; i < N; ++i)
      slots_[i].next_free = i + 1;
  }

  // nullptr when every slot is in use.
  [[nodiscard]] slot* allocate() noexcept {
    if (free_ == N)
      return base::refuse();
    slot& s = slots_[free_];
    free_ = s.next_free;
    return base::take(s);
  }

  [[nodiscard]] op_id id_of(const slot& s) const noexcept {
    return {static_cast<std::uint32_t>(&s - slots_.data()), s.generation};
  }

  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return N; }

  template <class F>
  void for_each_live(F&& f) {
    for (auto& s : slots_)
      if (s.state != slot_state::free)
        f(s);
  }

private:
  slot* find(std::uint32_t index) noexcept { return index < N ? &slots_[index] : nullptr; }
  void unlink(slot& s) noexcept {
    s.next_free = free_;
    free_ = static_cast<std::uint32_t>(&s - slots_.data());
  }

  std::array<slot, N> slots_{};
  std::uint32_t free_ = 0;
};

} // namespace vtr::io
