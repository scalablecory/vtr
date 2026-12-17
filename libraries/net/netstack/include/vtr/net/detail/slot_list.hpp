// Intrusive doubly linked lists of connection slots, through a link member of the slot
// (decision 0113 item 15): the stack keeps the slots a full table may reclaim or evict, the
// connections waiting for room in a listener's backlog and those whose output waits for a
// retry in such lists, so nothing per SYN or per open walks the table. A slot is in at most
// one list per link member; a slot never moves while in a list (slot_chunks.hpp). For the
// stack only (stack.hpp); its tests use it.
#pragma once

#include <cstddef>
#include <cstdint>

namespace vtr::net::detail {

// A slot's place in one list: null ends while it is first or last (or in none).
template <class Slot>
struct slot_link {
  Slot* prev = nullptr;
  Slot* next = nullptr;
};

// The list of slots linked through `Slot::*Link`, oldest first.
template <class Slot, slot_link<Slot> Slot::* Link>
class slot_list {
public:
  [[nodiscard]] Slot* front() const noexcept { return head_; }
  [[nodiscard]] Slot* back() const noexcept { return tail_; }
  [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] static Slot* next(const Slot& s) noexcept { return (s.*Link).next; }
  [[nodiscard]] static Slot* prev(const Slot& s) noexcept { return (s.*Link).prev; }

  void push_back(Slot& s) noexcept { insert_after(tail_, s); }
  // `s` after `at` (null: first).
  void insert_after(Slot* at, Slot& s) noexcept {
    slot_link<Slot>& link = s.*Link;
    link.prev = at;
    link.next = at != nullptr ? (at->*Link).next : head_;
    (link.next != nullptr ? (link.next->*Link).prev : tail_) = &s;
    (at != nullptr ? (at->*Link).next : head_) = &s;
    ++size_;
  }
  // `s`, which is in this list, out of it.
  void erase(Slot& s) noexcept {
    slot_link<Slot>& link = s.*Link;
    (link.prev != nullptr ? (link.prev->*Link).next : head_) = link.next;
    (link.next != nullptr ? (link.next->*Link).prev : tail_) = link.prev;
    link = {};
    --size_;
  }

private:
  Slot* head_ = nullptr;
  Slot* tail_ = nullptr;
  std::size_t size_ = 0;
};

// Which list a slot's kind_link is in (slot_lists; `waiting`: its listener's).
enum class slot_kind : std::uint8_t { none, half_open, time_wait, fin_done, orphan, waiting };

// Silent orphans are listed by how many timeouts in a row they have had, this many lists,
// the last holding every count from its own up.
inline constexpr unsigned silent_lists = 16;

// The stack's lists of TCP slots, in its table run (stack::classify keeps them). A slot is in
// one of the `kind` lists through its `kind_link` (or a listener's `waiting` list, the stack's
// listener_slot), a silent orphan in one of `silent` too, and output waiting for a retry in
// `blocked`. `draining` counts the connections in a closing state whose peer still answers.
template <class Slot>
struct slot_lists {
  using kind_list = slot_list<Slot, &Slot::kind_link>;
  kind_list half_open; // SYN-RECEIVED, not accepted: by when taken, oldest first
  kind_list time_wait; // closed by the application, in TIME-WAIT
  kind_list fin_done;  // closed, all data acknowledged, waiting only on FINs
  kind_list orphans;   // closed, data or a FIN outstanding: by when closed, oldest first
  slot_list<Slot, &Slot::silent_link> silent[silent_lists]; // orphans whose peer went silent
  slot_list<Slot, &Slot::blocked_link> blocked;             // output waiting for the retry
  std::size_t draining = 0;
};

} // namespace vtr::net::detail
