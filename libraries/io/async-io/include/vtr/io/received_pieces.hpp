// What a stream has received and its reader has not consumed, for a backend whose system writes
// into buffers that it is given (io_uring, and Windows'): the filled buffers in their order, each
// a piece of its own. It is the half of a receive_stream (receive_stream.hpp) that needs no
// system: data(), consume() and take(), and the join for a wait that asks for more than one piece.
//
// Each buffer begins with a head of `head_size` bytes that links it and counts its holders: the
// list, every lease of take(), and an operation that still writes behind its bytes. The last of
// them gives the buffer back. So nothing is allocated for a piece; whoever lends the buffers
// leaves that room in front (lease::headroom).
//
// A join copies all that is there into one block of pages with room for as much again, or for
// what the caller asks. What the system receives next goes behind it, without a copy
// (room_behind). Who joins as soon as there are two pieces holds memory for the bytes, and not a
// buffer for each time that some came. Single-threaded.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/growing_op_table.hpp>

namespace vtr::io {

// The list (the header comment).
class received_pieces {
  struct head;

public:
  // What a buffer leaves free before the bytes that are received into it.
  static constexpr std::uint32_t head_size = 48;
  // The most that lies together: a wait for more would never end.
  static constexpr std::size_t largest = std::size_t{1} << 30;

  received_pieces() noexcept = default;
  received_pieces(const received_pieces&) = delete;
  received_pieces& operator=(const received_pieces&) = delete;
  ~received_pieces() { clear(); }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  // The first piece's bytes that are not consumed.
  [[nodiscard]] std::span<const std::byte> first() const noexcept {
    return first_ == nullptr
               ? std::span<const std::byte>{}
               : std::span<const std::byte>(first_->at(first_->begin), first_->end - first_->begin);
  }

  // `filled`'s bytes, at least one, come behind what is there. Its headroom is the head's.
  void append(vtr::lease filled) noexcept;
  // The same by a copy, for bytes that nobody asked for yet: they hold no buffer of a pool, which
  // others may be out of. They go behind the last piece when that is a block with room, else into
  // a block of their own from `pages`. What is there already stays where it lies.
  [[gnu::noinline]] inline void append_copy(const op_page_source& pages,
                                            std::span<const std::byte> bytes) noexcept;
  // Consumes bytes of the first piece. Panics when it has fewer.
  void consume(std::size_t count) noexcept;
  // Gives bytes of the first piece away. Panics when it has fewer, and for none.
  [[nodiscard]] vtr::lease take(std::size_t count) noexcept;
  // All that is there lies together then, with room for `room` bytes behind it at least; memory
  // from `pages`, which outlives every lease. Out of line: most readers never have two pieces.
  // Two pieces need no block when the second was received behind a headroom that the first fits
  // into, beside the head, and `room` is 0.
  [[gnu::noinline]] inline void join(const op_page_source& pages, std::size_t room = 0) noexcept;
  // For who waits with a part of what it wants, before the system is asked to tell of more: the
  // part may lie here for as long as the peer is silent. It moves into a block of about its own
  // size, so that it holds no buffer of a pool, which others may be out of, and no block that a
  // burst before it made large. Nothing moves when it lies in such a block.
  [[gnu::noinline]] inline void settle(const op_page_source& pages) noexcept;

  // The least that is worth a receive.
  static constexpr std::uint32_t least_room = 512;
  // Where the system may write what comes next: behind the bytes of a joined block that is all
  // there is. That block is replaced first when it has room for less than `room` and a quarter of
  // what is there, or is far larger than both. Empty when there is none: the system then needs a
  // buffer.
  [[nodiscard]] std::span<std::byte> room_behind(std::size_t room = least_room) noexcept;
  // For an operation that writes there: it is a holder from hold_last() until landed(), which
  // says how many bytes came (0 after a clear(), which wants no more). `block` is what
  // hold_last() gave. Nothing is appended or joined in between.
  [[nodiscard]] void* hold_last() noexcept;
  void landed(void* block, std::size_t count) noexcept;

  void clear() noexcept;

private:
  // In front of each buffer's bytes; offsets count from the buffer's start, where this lies.
  struct head {
    head* next;
    vtr::release_fn release; // the lender's
    void* ctx;
    std::uint32_t begin; // the first byte that is not consumed
    std::uint32_t end;
    std::uint32_t capacity; // all of the buffer, this included
    std::uint32_t holders;

    [[nodiscard]] std::byte* at(std::uint32_t offset) noexcept {
      return reinterpret_cast<std::byte*>(this) + offset;
    }
  };
  // A joined block's head, and who gave its pages.
  struct block_head : head {
    op_page_source pages;
    static void give_back(void*, std::byte* storage) noexcept {
      auto* const block = reinterpret_cast<block_head*>(storage);
      const op_page_source from = block->pages;
      from.give(from.ctx, storage, block->capacity);
    }
  };
  static_assert(sizeof(head) <= head_size);
  static constexpr std::size_t page = 4096; // what a block is a multiple of

  static void drop(void* piece, std::byte*) noexcept {
    auto* const p = static_cast<head*>(piece);
    if (--p->holders == 0)
      p->release(p->ctx, reinterpret_cast<std::byte*>(p));
  }
  void pass(std::uint32_t count) noexcept {
    size_ -= count;
    if ((first_->begin += count) == first_->end) {
      head* const used = first_;
      first_ = used->next;
      if (first_ == nullptr)
        last_ = nullptr;
      drop(used, nullptr);
    }
  }
  // A block for all that is there and `room` bytes behind it.
  [[nodiscard]] std::size_t block_for(std::size_t room) const noexcept {
    return (sizeof(block_head) + size_ + room + page - 1) / page * page;
  }
  // An empty one of so many bytes, its head included.
  [[nodiscard]] static inline head* new_block(const op_page_source& pages,
                                              std::size_t bytes) noexcept;
  inline void gather(const op_page_source& pages, std::size_t block_bytes) noexcept;
  [[nodiscard]] bool is_block() const noexcept {
    return first_ != nullptr && first_ == last_ && first_->release == &block_head::give_back;
  }

  head* first_ = nullptr; // in their order; each has a byte that is not consumed
  head* last_ = nullptr;
  std::size_t size_ = 0; // of all pieces' bytes
};

inline void received_pieces::append(vtr::lease filled) noexcept {
  VTR_ASSERT(filled.size() != 0 && filled.offset() >= head_size);
  const std::uint32_t from = filled.offset(), to = from + filled.size();
  const vtr::lease::raw raw = filled.detach();
  VTR_ASSERT(reinterpret_cast<std::uintptr_t>(raw.storage) % alignof(head) == 0);
  auto* const piece =
      new (raw.storage) head{nullptr, raw.release, raw.ctx, from, to, raw.capacity, 1};
  (last_ == nullptr ? first_ : last_->next) = piece;
  last_ = piece;
  size_ += to - from;
}

inline void received_pieces::consume(std::size_t count) noexcept {
  VTR_ASSERT(count <= first().size()); // more was consumed than data() shows
  if (count == 0)
    return;
#ifdef VTR_DEBUG_FILL
  std::memset(first_->at(first_->begin), 0xdd, count);
#endif
  pass(static_cast<std::uint32_t>(count));
}

inline vtr::lease received_pieces::take(std::size_t count) noexcept {
  VTR_ASSERT(count != 0 && count <= first().size()); // more was taken than data() shows
  const auto n = static_cast<std::uint32_t>(count);
  ++first_->holders;
  vtr::lease given(first_->at(first_->begin), n, &drop, first_);
  given.commit(n);
  pass(n);
  return given;
}

void received_pieces::join(const op_page_source& pages, std::size_t room) noexcept {
  if (room == 0 && first_ != nullptr && first_->next == last_ && first_ != last_ &&
      last_->release != &block_head::give_back) { // whose head is a larger one
    const auto front = first();
    if (last_->begin - head_size >= front.size()) { // nobody has a lease there yet
      head* const into = last_;
      const auto moved = static_cast<std::uint32_t>(front.size());
      std::memcpy(into->at(into->begin - moved), front.data(), moved);
      pass(moved);
      into->begin -= moved;
      size_ += moved;
      return;
    }
  }
  // What room_behind(room) asks for is there then.
  gather(pages, block_for(std::max(size_, size_ / 4 + room)));
}

void received_pieces::settle(const op_page_source& pages) noexcept {
  const std::size_t own = block_for(size_ / 4 + least_room);
  if (size_ != 0 && !(is_block() && first_->capacity <= 2 * own))
    gather(pages, own);
}

received_pieces::head* received_pieces::new_block(const op_page_source& pages,
                                                  std::size_t bytes) noexcept {
  void* const memory = pages.take(pages.ctx, bytes);
  if (memory == nullptr)
    out_of_memory("received bytes that are joined", bytes);
  return new (memory) block_head{{.next = nullptr,
                                  .release = &block_head::give_back,
                                  .ctx = nullptr,
                                  .begin = sizeof(block_head),
                                  .end = sizeof(block_head),
                                  .capacity = static_cast<std::uint32_t>(bytes),
                                  .holders = 1},
                                 pages};
}

void received_pieces::append_copy(const op_page_source& pages,
                                  std::span<const std::byte> bytes) noexcept {
  VTR_ASSERT(!bytes.empty());
  if (last_ == nullptr || last_->release != &block_head::give_back ||
      last_->capacity - last_->end < bytes.size()) {
    head* const block =
        new_block(pages, (sizeof(block_head) + bytes.size() + page - 1) / page * page);
    (last_ == nullptr ? first_ : last_->next) = block;
    last_ = block;
  }
  std::memcpy(last_->at(last_->end), bytes.data(), bytes.size());
  last_->end += static_cast<std::uint32_t>(bytes.size());
  size_ += bytes.size();
}

// All that is there goes into a new block of `bytes`, which has room for it.
void received_pieces::gather(const op_page_source& pages, std::size_t bytes) noexcept {
  head* const block = new_block(pages, bytes);
  const std::size_t all = size_;
  while (first_ != nullptr) {
    const auto piece = first();
    std::memcpy(block->at(block->end), piece.data(), piece.size());
    block->end += static_cast<std::uint32_t>(piece.size());
    pass(static_cast<std::uint32_t>(piece.size()));
  }
  first_ = last_ = block;
  size_ = all;
}

inline std::span<std::byte> received_pieces::room_behind(std::size_t room) noexcept {
  if (!is_block())
    return {};
  if (first_->capacity - first_->end < size_ / 4 + room ||
      first_->capacity > 4 * (size_ + room + page))
    join(static_cast<block_head*>(first_)->pages, room);
  return {first_->at(first_->end), first_->capacity - first_->end};
}

inline void* received_pieces::hold_last() noexcept {
  ++last_->holders;
  return last_;
}

inline void received_pieces::landed(void* block, std::size_t count) noexcept {
  auto* const piece = static_cast<head*>(block);
  if (piece == last_) {
    piece->end += static_cast<std::uint32_t>(count);
    size_ += count;
  } else if (count != 0) {
    // All before it was consumed meanwhile: what came makes it a piece again, also when a
    // lease still holds bytes before these.
    piece->end += static_cast<std::uint32_t>(count);
    piece->next = nullptr;
    (last_ == nullptr ? first_ : last_->next) = piece;
    last_ = piece;
    size_ += count;
    return; // the operation's hold is the list's now
  }
  drop(piece, nullptr);
}

inline void received_pieces::clear() noexcept {
  while (first_ != nullptr)
    pass(first_->end - first_->begin);
}

} // namespace vtr::io
