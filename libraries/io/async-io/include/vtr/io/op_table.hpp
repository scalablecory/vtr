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
// (finish_slot) -> free at the terminal completion.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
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
  std::size_t exhausted = 0;
};

// N slots inside the table, or (N = std::dynamic_extent) slots in storage the owner
// passes to the constructor, so the count can be a parameter of a class that is not a
// template (uring::sized_ring).
template <class Payload, std::size_t N = std::dynamic_extent>
class op_table {
  static constexpr bool dynamic = N == std::dynamic_extent;
  static_assert(dynamic || (N > 0 && N < 0xffffffffu));

public:
  using slot = op_slot<Payload>;

  op_table() noexcept
    requires(!dynamic)
  {
    link();
  }
  explicit op_table(std::span<slot> storage) noexcept
    requires dynamic
      : slots_(storage) {
    VTR_ASSERT(!storage.empty() && storage.size() < 0xffffffffu);
    link();
  }
  op_table(const op_table&) = delete;
  op_table& operator=(const op_table&) = delete;

  // nullptr when every slot is in use.
  [[nodiscard]] slot* allocate() noexcept {
    if (free_ == slots_.size()) {
      ++stats_.exhausted;
      return nullptr;
    }
    slot& s = slots_[free_];
    free_ = s.next_free;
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

  [[nodiscard]] op_id id_of(const slot& s) const noexcept {
    return {static_cast<std::uint32_t>(&s - slots_.data()), s.generation};
  }

  // The slot for `id` if it is still the same operation, else nullptr (stale).
  [[nodiscard]] slot* lookup(op_id id) noexcept {
    if (id.index >= slots_.size())
      return nullptr;
    slot& s = slots_[id.index];
    if (s.generation != id.generation || s.state == slot_state::free)
      return nullptr;
    return &s;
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
    s.payload = Payload{};
    if (++s.generation == 0)
      s.generation = 1;
    s.next_free = free_;
    free_ = static_cast<std::uint32_t>(&s - slots_.data());
    --in_use_;
  }

  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }
  [[nodiscard]] const op_table_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }

  template <class F>
  void for_each_live(F&& f) {
    for (auto& s : slots_)
      if (s.state != slot_state::free)
        f(s);
  }

private:
  void link() noexcept {
    for (std::uint32_t i = 0; i < slots_.size(); ++i)
      slots_[i].next_free = i + 1;
  }
  std::conditional_t<dynamic, std::span<slot>, std::array<slot, dynamic ? 1 : N>> slots_{};
  std::uint32_t free_ = 0;
  std::size_t in_use_ = 0;
  op_table_stats stats_{};
};

} // namespace vtr::io
