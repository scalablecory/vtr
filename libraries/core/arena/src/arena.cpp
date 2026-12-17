// The arena's slow path (decision 0114 item 2): blocks taken and given back, rewind,
// release and adopt. The inline bump is in vtr/arena/arena.hpp.
//
// A block's header (arena::block), at its start:
//   next     the block taken before it (blocks_ is the newest);
//   release  how it goes back: a pool page's release function (from lease::detach()), with
//            `ctx` its pool; keep_room for a caller's room, which never goes back; nullptr
//            for a block from the heap, given back through arena_memory::give, with `ctx`
//            telling a heap page (heap_page) from a run (nullptr);
//   bytes    its size, header included;
//   held     its bytes plus every older block's (held() is the newest block's).
// Every block's room starts header_bytes after its header and ends on fast_align.
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::alloc {

void* default_take(void*, std::size_t bytes, std::size_t align) noexcept {
  return default_pool::allocate(bytes, align);
}
void default_give(void*, void* p, std::size_t bytes, std::size_t align) noexcept {
  default_pool::deallocate(p, bytes, align);
}

alignas(arena::fast_align) std::byte arena::empty_[arena::fast_align];

namespace {

// A caller's room: never given back. Only its address is used.
void keep_room(void*, std::byte*) noexcept {}
// The `ctx` of a page-sized block from the heap.
char heap_page_tag;
void* const heap_page = &heap_page_tag;

constexpr std::uintptr_t align_down(std::uintptr_t v, std::size_t a) noexcept {
  return v & ~(std::uintptr_t{a} - 1);
}
constexpr std::uintptr_t align_to(std::uintptr_t v, std::size_t a) noexcept {
  return (v + (a - 1)) & ~(std::uintptr_t{a} - 1);
}

} // namespace

arena::arena(std::span<std::byte> room, arena_memory* more) noexcept : memory_(more) {
  static_assert(std::is_same_v<decltype(block::release), vtr::release_fn>);
  static_assert(header_bytes % fast_align == 0 && header_bytes >= sizeof(block));
  const auto first = reinterpret_cast<std::uintptr_t>(room.data());
  const std::uintptr_t start = align_to(first, fast_align);
  const std::uintptr_t stop = align_down(first + room.size(), fast_align);
  if (room.empty() || start > stop || stop - start <= header_bytes)
    return; // no room
  const std::size_t bytes = stop - start;
  blocks_ = current_ =
      ::new (reinterpret_cast<void*>(start)) block{nullptr, &keep_room, nullptr, bytes, bytes};
  cur_ = reinterpret_cast<std::byte*>(start) + header_bytes;
  end_ = reinterpret_cast<std::byte*>(stop);
}

namespace {

// Where a block's room starts and ends.
template <class B>
std::byte* room_of(B* b, std::size_t header) noexcept {
  return reinterpret_cast<std::byte*>(b) + header;
}
template <class B>
std::byte* end_of(B* b, std::size_t align) noexcept {
  return reinterpret_cast<std::byte*>(
      align_down(reinterpret_cast<std::uintptr_t>(b) + b->bytes, align));
}

} // namespace

std::size_t arena::held() const noexcept { return blocks_ == nullptr ? 0 : blocks_->held; }

void* arena::allocate_slow(std::size_t n, std::size_t align) noexcept {
  VTR_ASSERT(is_pow2(align));
  if (n == 0) // takes no room, at any alignment
    return reinterpret_cast<void*>(align_to(reinterpret_cast<std::uintptr_t>(cur_), align));
  arena_memory* const memory = memory_;
  if (n > max_request || align > max_request) {
    if (memory != nullptr)
      ++memory->stats.refusals;
    return nullptr;
  }
  // The current page, at an alignment the inline path does not serve.
  const auto end = reinterpret_cast<std::uintptr_t>(end_);
  std::uintptr_t at = align_to(reinterpret_cast<std::uintptr_t>(cur_), align);
  if (at <= end && n <= end - at) {
    cur_ = reinterpret_cast<std::byte*>(at + n);
    return reinterpret_cast<void*>(at);
  }
  if (memory == nullptr)
    return nullptr; // a room alone: nothing to draw from
  block* const taken = take_block(*memory, n, align);
  if (taken == nullptr) {
    ++memory->stats.refusals;
    return nullptr;
  }
  taken->held = taken->bytes + (blocks_ != nullptr ? blocks_->held : 0);
  blocks_ = taken;
  if (taken->held > memory->stats.peak_held)
    memory->stats.peak_held = taken->held;

  const auto room = reinterpret_cast<std::uintptr_t>(room_of(taken, header_bytes));
  at = align_to(room, align);
  std::byte* const block_end = end_of(taken, fast_align);
  // A page becomes current only when it leaves more room than the current page has; a run
  // never does. Either way what this request took counts in used().
  const auto left = static_cast<std::size_t>(block_end - reinterpret_cast<std::byte*>(at + n));
  if (taken->ctx != nullptr || taken->release != nullptr) { // a page
    if (left > static_cast<std::size_t>(end_ - cur_)) {
      if (current_ != nullptr)
        retired_ += static_cast<std::size_t>(cur_ - room_of(current_, header_bytes));
      current_ = taken;
      cur_ = reinterpret_cast<std::byte*>(at + n);
      end_ = block_end;
      return reinterpret_cast<void*>(at);
    }
  }
  retired_ += at + n - room;
  return reinterpret_cast<void*>(at);
}

arena::block* arena::take_block(arena_memory& memory, std::size_t n, std::size_t align) noexcept {
  // Every room starts on fast_align, so this much padding aligns any request in a block.
  const std::size_t need = n + (align > fast_align ? align - fast_align : 0);
  std::size_t page = memory.pages != nullptr ? memory.pages->buffer_size() : memory.page_bytes;
  page = align_down(page, fast_align);
  if (page > header_bytes && need <= page - header_bytes) {
    block* fresh = nullptr;
    if (memory.pages != nullptr) {
      if (vtr::lease lent = memory.pages->try_acquire()) {
        const vtr::lease::raw raw = lent.detach();
        fresh = ::new (static_cast<void*>(raw.storage))
            block{blocks_, raw.release, raw.ctx, raw.capacity, 0};
      }
    } else if (void* got = memory.take(memory.ctx, page, fast_align)) {
      fresh = ::new (got) block{blocks_, nullptr, heap_page, page, 0};
    }
    if (fresh != nullptr) {
      ++memory.stats.pages_taken;
      return fresh;
    }
  }
  // Larger than a page's room, or no page to be had: a run of the request's size.
  void* got = memory.take(memory.ctx, header_bytes + need, fast_align);
  if (got == nullptr)
    return nullptr;
  ++memory.stats.runs_taken;
  return ::new (got) block{blocks_, nullptr, nullptr, header_bytes + need, 0};
}

namespace {

// Gives one block back to where it came from, counting it in `m`'s stats.
template <class B>
void give_back(B* b, arena_memory* m) noexcept {
  if (b->release != nullptr) { // a pool page (a room never reaches here)
    b->release(b->ctx, reinterpret_cast<std::byte*>(b));
    ++m->stats.pages_given;
    return;
  }
  const bool page = b->ctx == heap_page;
  m->give(m->ctx, b, b->bytes, arena::fast_align);
  ++(page ? m->stats.pages_given : m->stats.runs_given);
}

} // namespace

void arena::rewind(position to) noexcept {
  // `to` must still be in the list: reading headers only, before anything goes back.
  for (block* b = blocks_; b != to.blocks; b = b->next)
    if (b == nullptr)
      vtr::panic("arena: rewind to a position already rewound past");
  if (to.current == current_)
    VTR_ASSERT(to.cur <= cur_);
  peak_ = peak();
  arena_memory* const m = memory_;
  if (m != nullptr && peak_ > m->stats.peak_used)
    m->stats.peak_used = peak_;
  block* newer = blocks_;
  blocks_ = to.blocks;
  current_ = to.current;
  cur_ = to.cur;
  end_ = current_ != nullptr ? end_of(current_, fast_align) : empty_;
  retired_ = to.retired;
  while (newer != to.blocks) { // no field of the arena is touched from here
    block* next = newer->next;
    give_back(newer, m);
    newer = next;
  }
}

void arena::release() noexcept {
  block* const list = blocks_;
  arena_memory* const m = memory_;
  peak_ = peak();
  if (m != nullptr && peak_ > m->stats.peak_used)
    m->stats.peak_used = peak_;
  // A caller's room is the oldest block, and stays.
  block* room = nullptr;
  for (block* b = list; b != nullptr; b = b->next)
    if (b->next == nullptr && b->release == &keep_room)
      room = b;
  retired_ = 0;
  if (room != nullptr) {
    blocks_ = current_ = room;
    cur_ = room_of(room, header_bytes);
    end_ = end_of(room, fast_align);
  } else {
    blocks_ = current_ = nullptr;
    cur_ = end_ = empty_;
  }
  if (list == room)
    return;
  ++m->stats.arenas;
  for (block* b = list; b != room;) { // no field of the arena is touched from here
    block* next = b->next;
    give_back(b, m);
    b = next;
  }
}

void arena::adopt(arena& from) noexcept {
  VTR_ASSERT(&from != this && blocks_ == nullptr && memory_ == from.memory_);
  cur_ = from.cur_;
  end_ = from.end_;
  current_ = from.current_;
  blocks_ = from.blocks_;
  retired_ = from.retired_;
  from.peak_ = from.peak();
  from.cur_ = from.end_ = empty_;
  from.current_ = from.blocks_ = nullptr;
  from.retired_ = 0;
}

} // namespace vtr::alloc
