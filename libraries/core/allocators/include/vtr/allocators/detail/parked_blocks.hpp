// The free blocks default_pool has sorted by chunk (decision 0235; pool.hpp is the one user).
//
// A free puts a block on its CPU's list for the block's bucket, whatever chunk it is from, so
// taking one chunk's blocks off those lists means a walk of all of them. `parking` holds
// blocks the pool has moved off its lists, each on a list in the header of its own chunk (one
// list per bucket, `parked_blocks`): a chunk all of whose blocks are parked leaves with them
// in constant time. The chunks holding parked blocks of a bucket are on a doubly linked list
// per bucket, so an allocation finds one at once.
//
// One owner, no synchronization. A parked block's first word is its link.
#pragma once

#include <cstddef>
#include <vtr/allocators/detail/free_block.hpp>

namespace vtr::alloc::pool_detail {

// In a chunk's header: its parked blocks.
template <std::size_t Buckets>
struct parked_blocks {
  // The chunk's parked blocks of one bucket, and the chunk's neighbours on the list of chunks
  // that have some (`next` and `prev` mean nothing while `first` is nullptr).
  struct list {
    void* first = nullptr;
    parked_blocks* next = nullptr;
    parked_blocks* prev = nullptr;
  };
  list of[Buckets];
  std::size_t count = 0; // parked, of every bucket
};

// The owner's side: per bucket, the chunks with parked blocks.
template <std::size_t Buckets>
class parking {
public:
  using chunk_blocks = parked_blocks<Buckets>;

  // Parks `n` blocks of bucket b, linked from `first` to `last`, which lie in chunk c.
  void park(chunk_blocks& c, std::size_t b, void* first, void* last, std::size_t n) noexcept {
    auto& own = c.of[b];
    if (!own.first) {
      own.next = chunks_[b];
      own.prev = nullptr;
      if (own.next)
        own.next->of[b].prev = &c;
      chunks_[b] = &c;
    }
    link_free(last, own.first);
    own.first = first;
    c.count += n;
    moved_ += n;
  }
  // A parked block of bucket b, parked no more, or nullptr.
  void* take(std::size_t b) noexcept {
    chunk_blocks* c = chunks_[b];
    if (!c)
      return nullptr;
    auto& own = c->of[b];
    void* p = own.first;
    own.first = next_free(p);
    --c->count;
    --moved_;
    if (!own.first)
      unlink(*c, b);
    return p;
  }
  // Chunk c goes away, its parked blocks with it.
  void drop(chunk_blocks& c) noexcept {
    for (std::size_t b = 0; b < Buckets; ++b)
      if (c.of[b].first)
        unlink(c, b);
  }
  // Blocks parked and not taken again since the start, those of chunks dropped included.
  [[nodiscard]] std::size_t moved() const noexcept { return moved_; }

private:
  void unlink(chunk_blocks& c, std::size_t b) noexcept {
    auto& own = c.of[b];
    if (own.next)
      own.next->of[b].prev = own.prev;
    if (own.prev)
      own.prev->of[b].next = own.next;
    else
      chunks_[b] = own.next;
  }

  chunk_blocks* chunks_[Buckets] = {}; // the first chunk with parked blocks of each bucket
  std::size_t moved_ = 0;
};

} // namespace vtr::alloc::pool_detail
