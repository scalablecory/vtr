// The submission queue of a bus driver that serializes its operations (the BCM2835 bus
// drivers: BSC, SPI0, the AUX SPIs, DMA; designware's I2C, SSI and I2S controllers): an
// op_table of Depth slots and the ids of the operations waiting for the bus, in submission
// order. Every queued operation holds a slot, so the queue never overflows: a full table is
// the awaiter's no_buffer_space. Payload has a `bool cancel` that the driver's Ops::cancel
// sets.
//
// Nothing here resumes a coroutine with the driver's state half-updated: complete() is
// called by the driver after it has finished with the slot, and a coroutine resumed from
// it may submit again (push) or cancel (sets a flag only).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/io/op_table.hpp>

namespace vtr::io {

// Depth operations' slots and the order they wait in (see the header comment). Single
// core: the driver's poll and the submitting tasks run on one core.
template <class Payload, std::size_t Depth>
class op_queue {
  static_assert(Depth >= 1);

public:
  using table_type = op_table<Payload, Depth>;
  using slot = typename table_type::slot;

  op_queue() noexcept = default;
  op_queue(const op_queue&) = delete;
  op_queue& operator=(const op_queue&) = delete;

  table_type& table() noexcept { return table_; }
  [[nodiscard]] const table_type& table() const noexcept { return table_; }

  // Appends a submitted operation.
  void push(slot& op) noexcept {
    ids_[(head_ + count_) % Depth] = table_.id_of(op);
    ++count_;
  }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }

  // The operation at the head, or nullptr (and the id of what it returns).
  slot* front(op_id& id) noexcept {
    while (count_ != 0) {
      id = ids_[head_];
      if (slot* s = table_.lookup(id))
        return s;
      drop_head(); // a stale id: cannot happen while every queued op holds its slot
    }
    return nullptr;
  }
  void pop() noexcept {
    if (count_ != 0)
      drop_head();
  }

  // Whether a queued operation's cancel was requested.
  [[nodiscard]] bool any_canceled() const noexcept {
    for (std::size_t i = 0; i < count_; ++i)
      if (const slot* s = const_cast<table_type&>(table_).lookup(ids_[(head_ + i) % Depth]);
          s != nullptr && s->payload.cancel)
        return true;
    return false;
  }

  // Takes the first queued operation whose cancel was requested out of the queue and
  // completes it with `result` (nothing of it reached the bus). True if there was one.
  bool complete_canceled(std::int64_t result) noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
      const op_id id = ids_[(head_ + i) % Depth];
      slot* s = table_.lookup(id);
      if (s == nullptr || !s->payload.cancel)
        continue;
      for (std::size_t k = i; k + 1 < count_; ++k)
        ids_[(head_ + k) % Depth] = ids_[(head_ + k + 1) % Depth];
      --count_;
      complete(id, result);
      return true;
    }
    return false;
  }

  // The terminal completion of `id`: resumes its waiter (or frees an abandoned slot).
  void complete(op_id id, std::int64_t result) noexcept {
    if (auto h = table_.complete(id, result))
      h.resume();
  }

  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }

private:
  void drop_head() noexcept {
    head_ = (head_ + 1) % Depth;
    --count_;
  }

  table_type table_;                 // the slots, which own the operations' buffers
  std::array<op_id, Depth> ids_{};   // a ring of the queued operations' ids
  std::size_t head_ = 0, count_ = 0; // the ring's first entry and its length
};

} // namespace vtr::io
