// An op_table whose slots come in chunks from a page source as operations need them
// (decision 0124 item 1): for a backend whose operations in flight the load sets (io_uring,
// the simulator), not a device queue's depth. The slot transitions are op_table.hpp's.
//
// - A chunk holds per_chunk slots (about chunk_bytes of them). allocate() takes a free slot
//   of a held chunk, or takes a new chunk from the source; when the source refuses, it
//   returns nullptr at once (counted in stats().exhausted): the operation fails, nothing
//   waits (decision 0124 item 3).
// - A slot never moves while its chunk is held, so an awaiter and the backend may keep a
//   pointer to it; its chunk is held while any of its slots is not free.
// - A chunk left wholly free is given back to the source, except one (the spare, so a load
//   at a chunk's edge does not take and give a chunk per operation). Inside for_each_live
//   nothing is given back until the walk ends.
// - Ids are {index, generation}: index / per_chunk is the chunk, the rest the slot in it.
//   A chunk taken again starts its slots' generations above every generation its slots had
//   when it was given back, so an id from before never matches a slot of the new chunk.
// - allocate, release and lookup read a few words whatever the table holds; taking a chunk
//   scans the directory for an unused entry (once per chunk), giving one back walks its slots.
// Single-threaded: one backend's core. Sources: netstack's slot_chunks (decision 0113 item 15)
// is the same shape for the stack's connection slots.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/io/op_table.hpp>

namespace vtr::io {

// Where a growing_op_table's chunks and directory come from: `take` returns `bytes` of
// memory aligned for any slot (a page run), or null when refused; `give` takes back what
// `take` returned, with the same size. Both must outlive the table.
struct op_page_source {
  void* ctx = nullptr;
  void* (*take)(void* ctx, std::size_t bytes) noexcept = nullptr;
  void (*give)(void* ctx, void* memory, std::size_t bytes) noexcept = nullptr;
};

// A growing table's slot: op_slot with its own number (its id's index).
template <class Payload>
struct growing_op_slot : op_slot<Payload> {
  std::uint32_t index = 0;
};

// The table of the header comment.
template <class Payload>
class growing_op_table
    : public detail::op_table_base<growing_op_table<Payload>, growing_op_slot<Payload>> {
  using base = detail::op_table_base<growing_op_table<Payload>, growing_op_slot<Payload>>;
  friend base;

public:
  using slot = growing_op_slot<Payload>;
  static constexpr std::size_t chunk_bytes = 16384;
  static constexpr std::uint32_t per_chunk =
      sizeof(slot) >= chunk_bytes ? 1 : static_cast<std::uint32_t>(chunk_bytes / sizeof(slot));

  // Holds no chunk until the first allocate. `source` must outlive the table.
  explicit growing_op_table(op_page_source source) noexcept : source_(source) {}
  // Destroys every slot (a lease still in one goes back to its pool) and gives back every
  // chunk and the directory. The backend has ended its operations first.
  ~growing_op_table() {
    for (std::uint32_t c = 0; c < directory_size_; ++c)
      if (directory_[c].slots != nullptr)
        drop(c);
    if (directory_ != nullptr)
      source_.give(source_.ctx, directory_, directory_size_ * sizeof(chunk));
  }

  // A free slot, taking a chunk when no held one has one; nullptr when the source refuses.
  [[nodiscard]] slot* allocate() noexcept {
    std::uint32_t c = open_;
    if (c == none) {
      c = grow();
      if (c == none)
        return base::refuse();
    }
    chunk& ch = directory_[c];
    slot& s = ch.slots[ch.free - c * per_chunk];
    ch.free = s.next_free;
    if (ch.taken++ == 0)
      --wholly_free_;
    if (ch.free == none)
      close(c);
    return base::take(s);
  }

  [[nodiscard]] op_id id_of(const slot& op) const noexcept { return {op.index, op.generation}; }

  // Where its memory comes from: for what else a backend keeps for its operations.
  [[nodiscard]] const op_page_source& source() const noexcept { return source_; }
  // Slots held now (in held chunks, free or not).
  [[nodiscard]] std::size_t capacity() const noexcept { return std::size_t{held_} * per_chunk; }
  [[nodiscard]] std::uint32_t chunks_held() const noexcept { return held_; }

  // Calls `visit` on every slot that is not free. It may release slots (no chunk is given
  // back until the walk ends), not allocate them.
  template <class F>
  void for_each_live(F&& visit) {
    walking_ = true;
    for (std::uint32_t c = 0; c < directory_size_; ++c) {
      if (directory_[c].slots == nullptr)
        continue;
      for (std::uint32_t i = 0; i < per_chunk; ++i)
        if (slot& s = directory_[c].slots[i]; s.state != slot_state::free)
          visit(s);
    }
    walking_ = false;
    trim();
  }

private:
  static constexpr std::uint32_t none = 0xffffffffu;
  // A directory entry: a chunk's slots (null while not held), the first of its free slots
  // (an index, none when it has none), how many are taken, and its links in the list of
  // held chunks with a free slot (open_).
  struct chunk {
    slot* slots = nullptr;
    std::uint32_t free = none;
    std::uint32_t taken = 0;
    std::uint32_t prev = none;
    std::uint32_t next = none;
  };

  slot* find(std::uint32_t index) noexcept {
    const std::uint32_t c = index / per_chunk;
    if (c >= directory_size_ || directory_[c].slots == nullptr)
      return nullptr;
    return &directory_[c].slots[index - c * per_chunk];
  }

  // `s` is free: back on its chunk's free list; a chunk it leaves wholly free is given back
  // when another wholly free one is held (outside a walk).
  void unlink(slot& s) noexcept {
    const std::uint32_t c = s.index / per_chunk;
    chunk& ch = directory_[c];
    if (ch.free == none)
      open(c);
    s.next_free = ch.free;
    ch.free = s.index;
    if (--ch.taken != 0)
      return;
    if (wholly_free_ != 0 && !walking_) {
      give_back(c);
      return;
    }
    ++wholly_free_;
  }

  // The open list: held chunks with a free slot, allocate() taking from its head.
  void open(std::uint32_t c) noexcept {
    chunk& ch = directory_[c];
    ch.prev = none;
    ch.next = open_;
    if (open_ != none)
      directory_[open_].prev = c;
    open_ = c;
  }
  void close(std::uint32_t c) noexcept {
    chunk& ch = directory_[c];
    if (ch.prev != none)
      directory_[ch.prev].next = ch.next;
    else
      open_ = ch.next;
    if (ch.next != none)
      directory_[ch.next].prev = ch.prev;
    ch.prev = ch.next = none;
  }

  // Takes a chunk into the lowest unused directory entry (growing the directory when none
  // is unused): its number, or none when the source refuses or the ids would run out.
  std::uint32_t grow() noexcept {
    std::uint32_t c = 0;
    while (c < directory_size_ && directory_[c].slots != nullptr)
      ++c;
    if (c == directory_size_ && !grow_directory())
      return none;
    if (std::uint64_t{c + 1} * per_chunk >= none)
      return none;
    void* memory = source_.take(source_.ctx, sizeof(slot) * per_chunk);
    if (memory == nullptr)
      return none;
    slot* slots = static_cast<slot*>(memory);
    for (std::uint32_t i = 0; i < per_chunk; ++i) {
      slot* s = ::new (static_cast<void*>(slots + i)) slot{};
      s->index = c * per_chunk + i;
      s->generation = generation_floor_;
      s->next_free = i + 1 < per_chunk ? s->index + 1 : none;
    }
    chunk& ch = directory_[c];
    ch.slots = slots;
    ch.free = c * per_chunk;
    ch.taken = 0;
    open(c);
    ++held_;
    ++wholly_free_;
    return c;
  }

  // Doubles the directory (to 4 entries at first). False when the source refuses.
  bool grow_directory() noexcept {
    const std::uint32_t size = directory_size_ == 0 ? 4 : directory_size_ * 2;
    void* memory = source_.take(source_.ctx, size * sizeof(chunk));
    if (memory == nullptr)
      return false;
    chunk* entries = static_cast<chunk*>(memory);
    for (std::uint32_t c = 0; c < size; ++c)
      ::new (static_cast<void*>(entries + c)) chunk(c < directory_size_ ? directory_[c] : chunk{});
    if (directory_ != nullptr)
      source_.give(source_.ctx, directory_, directory_size_ * sizeof(chunk));
    directory_ = entries;
    directory_size_ = size;
    return true;
  }

  // Chunk `c` (wholly free, not counted in wholly_free_) goes back to the source.
  void give_back(std::uint32_t c) noexcept {
    close(c);
    drop(c);
  }
  // Destroys chunk `c`'s slots, raising generation_floor_ above their generations, and gives
  // its memory back.
  void drop(std::uint32_t c) noexcept {
    chunk& ch = directory_[c];
    for (std::uint32_t i = 0; i < per_chunk; ++i) {
      slot& s = ch.slots[i];
      if (s.generation >= generation_floor_)
        generation_floor_ = s.generation + 1 == 0 ? 1 : s.generation + 1;
      s.~slot();
    }
    source_.give(source_.ctx, ch.slots, sizeof(slot) * per_chunk);
    ch = chunk{};
    --held_;
  }

  // After a walk: every wholly free chunk but one goes back.
  void trim() noexcept {
    for (std::uint32_t c = 0; c < directory_size_ && wholly_free_ > 1; ++c) {
      if (directory_[c].slots != nullptr && directory_[c].taken == 0) {
        give_back(c);
        --wholly_free_;
      }
    }
  }

  op_page_source source_;
  chunk* directory_ = nullptr; // directory_size_ entries, from the source
  std::uint32_t directory_size_ = 0;
  std::uint32_t open_ = none;          // the first held chunk with a free slot
  std::uint32_t held_ = 0;             // chunks held
  std::uint32_t wholly_free_ = 0;      // held chunks with no slot taken (one, but inside a walk)
  std::uint32_t generation_floor_ = 1; // a new chunk's first generation (see the top)
  bool walking_ = false;               // inside for_each_live: unlink gives nothing back
};

} // namespace vtr::io
