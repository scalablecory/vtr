// The arena's slow path (decision 0114 item 2): blocks taken and given back, rewind,
// release and adopt. The inline bump is in vtr/arena/arena.hpp.
//
// A block's header (arena::block), at its start:
//   next     the block taken before it (blocks_ is the newest);
//   release  how it goes back: a pool page's release function (from lease::detach()), with
//            `ctx` its pool; keep_room for a caller's room, which never goes back; nullptr
//            for a block from the heap, given back through page_supply::give, with `ctx`
//            telling a heap page (heap_page), a page in place of one that a pool refused
//            (page_run) and a run (nullptr) apart;
//   bytes    its size, header included;
//   held     its bytes plus every older block's (held() is the newest block's);
//   serial   its number from page_supply::serial (0 for a caller's room), or in a Debug build
//            one that no other block of the program has: a position names its newest block
//            by address and number, so a block taken later at the same address is not taken
//            for it.
// Every block's room starts header_bytes after its header and ends on fast_align.
#ifdef VTR_DEBUG_FILL
#include <atomic>
#endif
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
// The `ctx` of a page-sized block from the heap. heap_page: the supply has no pool, and may
// keep it as its spare. page_run: in place of a page that the pool refused; it goes back to
// the heap, and counts as a run.
char page_tags[2];
void* const heap_page = &page_tags[0];
void* const page_run = &page_tags[1];

constexpr std::uintptr_t align_down(std::uintptr_t v, std::size_t a) noexcept {
  return v & ~(std::uintptr_t{a} - 1);
}
constexpr std::uintptr_t align_to(std::uintptr_t v, std::size_t a) noexcept {
  return (v + (a - 1)) & ~(std::uintptr_t{a} - 1);
}

// A caller's room's serial number, and the next block's from `memory`.
#ifdef VTR_DEBUG_FILL
// A Debug build numbers the blocks of the whole program, so that no two have one number.
std::size_t room_serial() noexcept {
  static constinit std::atomic<std::size_t> last{0};
  return last.fetch_add(1, std::memory_order_relaxed) + 1;
}
std::size_t next_serial(page_supply& memory) noexcept { return memory.serial = room_serial(); }
#else
constexpr std::size_t room_serial() noexcept { return 0; }
std::size_t next_serial(page_supply& memory) noexcept { return ++memory.serial; }
#endif

} // namespace

arena::arena(std::span<std::byte> room, page_supply* more) noexcept : memory_(more) {
  static_assert(std::is_same_v<decltype(block::release), vtr::release_fn>);
  static_assert(header_bytes % fast_align == 0 && header_bytes >= sizeof(block));
  const auto first = reinterpret_cast<std::uintptr_t>(room.data());
  const std::uintptr_t start = align_to(first, fast_align);
  const std::uintptr_t stop = align_down(first + room.size(), fast_align);
  if (room.empty() || start > stop || stop - start <= header_bytes)
    return; // no room
  const std::size_t bytes = stop - start;
  blocks_ = current_ = ::new (reinterpret_cast<void*>(start))
      block{nullptr, &keep_room, nullptr, bytes, bytes, room_serial()};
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

// In a Debug build, overwrites a block's whole room, so that a late read shows
// (vtr::fill_returned, buffer_pool.hpp). Reads the block's header.
template <class B>
void fill_room(B* b) noexcept {
  vtr::fill_returned(room_of(b, arena::header_bytes), b->bytes - arena::header_bytes);
}

// A heap page of `bytes`: the memory's spare, else one from its heap (nullptr when it
// refuses). A spare kept under other hooks or of another size goes back first.
void* take_page(page_supply& memory, std::size_t bytes) noexcept {
  spare_page& spare = memory.spare;
  if (void* const page = spare.page) {
    if (spare.bytes == bytes && spare.give == memory.give && spare.ctx == memory.ctx) {
      spare.page = nullptr;
      return page;
    }
    spare.drain();
  }
  return memory.take(memory.ctx, bytes, arena::fast_align);
}

// A block for `n` bytes at `align`, linked before `next`: a page when the request fits a page's
// room and a page is to be had (from the pool, else the heap), else a run of the request's size
// from the heap; nullptr when the heap refuses. Counted in `memory`'s stats. A spare that can no
// longer be taken (a pool set, or pages too small) goes back first.
template <class B>
B* take_block(page_supply& memory, B* next, std::size_t n, std::size_t align) noexcept {
  constexpr std::size_t header = arena::header_bytes;
  // Every room starts on fast_align, so this much padding aligns any request in a block.
  const std::size_t need = n + (align > arena::fast_align ? align - arena::fast_align : 0);
  std::size_t page = memory.pages != nullptr ? memory.pages->buffer_size() : memory.page_bytes;
  page = align_down(page, arena::fast_align);
  if (memory.spare.page != nullptr && (memory.pages != nullptr || page <= header))
    memory.spare.drain();
  const std::size_t serial = next_serial(memory);
  if (page > header && need <= page - header) {
    B* fresh = nullptr;
    if (memory.pages != nullptr) {
      if (vtr::lease lent = memory.pages->try_acquire()) {
        const vtr::lease::raw raw = lent.detach();
        fresh = ::new (static_cast<void*>(raw.storage))
            B{next, raw.release, raw.ctx, raw.capacity, 0, serial};
      }
    }
    if (fresh == nullptr) {
      // With a pool there is no spare: a page from the heap, for the small pieces to come.
      if (void* got = take_page(memory, page)) {
        fresh = ::new (got) B{next, nullptr, heap_page, page, 0, serial};
        if (memory.pages != nullptr) [[unlikely]] {
          ++memory.stats.runs_taken;
          fresh->ctx = page_run;
          return fresh;
        }
      }
    }
    if (fresh != nullptr) [[likely]] {
      ++memory.stats.pages_taken;
      return fresh;
    }
  }
  void* got = memory.take(memory.ctx, header + need, arena::fast_align);
  if (got == nullptr)
    return nullptr;
  ++memory.stats.runs_taken;
  return ::new (got) B{next, nullptr, nullptr, header + need, 0, serial};
}

} // namespace

std::size_t arena::held() const noexcept { return blocks_ == nullptr ? 0 : blocks_->held; }

void* arena::first_from_spare(page_supply& memory, std::size_t n) noexcept {
  spare_page& spare = memory.spare;
  void* const page = spare.page;
  const std::size_t bytes = spare.bytes; // a page that held a block: above header_bytes
  if (page == nullptr || memory.pages != nullptr ||
      bytes != align_down(memory.page_bytes, fast_align) || n > bytes - header_bytes ||
      spare.give != memory.give || spare.ctx != memory.ctx)
    return nullptr; // take_block's general path decides
  spare.page = nullptr;
  blocks_ = current_ =
      ::new (page) block{nullptr, nullptr, heap_page, bytes, bytes, next_serial(memory)};
  ++memory.stats.pages_taken;
  if (bytes > memory.stats.peak_held)
    memory.stats.peak_held = bytes;
  std::byte* const room = room_of(current_, header_bytes);
  cur_ = room + n;
  end_ = static_cast<std::byte*>(page) + bytes;
  return room;
}

void* arena::allocate_slow(std::size_t n, std::size_t align) noexcept {
  // An empty arena's first block, most often the memory's spare page: a request's first
  // allocation, checked before allocate_more so that it saves no registers. A zero-byte
  // request never comes here at such an alignment: the inline path serves it.
  if (blocks_ == nullptr && memory_ != nullptr && align - 1 < fast_align &&
      ((small_pow2 >> align) & 1U) != 0)
    if (void* got = first_from_spare(*memory_, n)) // a room starts on fast_align
      return got;
  return allocate_more(n, align);
}

void* arena::allocate_more(std::size_t n, std::size_t align) noexcept {
  VTR_ASSERT(is_pow2(align));
  if (n == 0) // takes no room, at any alignment
    return reinterpret_cast<void*>(align_to(reinterpret_cast<std::uintptr_t>(cur_), align));
  page_supply* const memory = memory_;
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
  block* const taken = take_block(*memory, blocks_, n, align);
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

namespace {

// Gives one block back to where it came from, counting it in `m`'s stats: a heap page is
// kept as the memory's spare when it keeps one and has none. Counted before the call, so
// each call is a tail call.
template <class B>
void give_back(B* b, page_supply* m) noexcept {
  if (b->release != nullptr) { // a pool page (a room never reaches here)
    ++m->stats.pages_given;
    return b->release(b->ctx, reinterpret_cast<std::byte*>(b)); // the pool fills it
  }
  fill_room(b);
  if (b->ctx != heap_page) {
    ++m->stats.runs_given;
    return m->give(m->ctx, b, b->bytes, arena::fast_align);
  }
  ++m->stats.pages_given;
  spare_page& spare = m->spare;
  if (m->keep_spare && spare.page == nullptr) {
    spare.page = b;
    spare.bytes = b->bytes;
    spare.give = m->give;
    spare.ctx = m->ctx;
    return;
  }
  m->give(m->ctx, b, b->bytes, arena::fast_align);
}

// Gives back `first` and the blocks after it up to `stop` (not included), newest first.
// Out of line, and its callers' last call, so they are leaves that save no registers.
template <class B>
[[gnu::noinline]] void give_back_all(B* first, B* stop, page_supply* m) noexcept {
  while (first != stop) {
    B* const next = first->next;
    give_back(first, m);
    first = next;
  }
}

} // namespace

void spare_page::drain() noexcept {
  if (page == nullptr)
    return;
  void* const kept = page;
  page = nullptr;
  give(ctx, kept, bytes, arena::fast_align);
}

namespace {
[[noreturn, gnu::cold, gnu::noinline]] void not_its_mark() noexcept {
  vtr::panic("arena: rewind to a mark the arena does not have");
}
} // namespace

void arena::rewind(const position& to) noexcept {
  // `to` must still be in the list, by address and number: reading headers only, before
  // anything goes back. Its fields are read before any block does (`to` may be in one).
  block* const stop = to.blocks;
  block* b = blocks_;
  for (; b != stop; b = b->next)
    if (b == nullptr)
      not_its_mark();
  // With no block, by the arena's own address: a mark of another empty arena is not its.
  if ((b != nullptr ? b->serial : reinterpret_cast<std::size_t>(this)) != to.serial)
    not_its_mark();
  // In the same current page, a position past where the page is (a shrink below it) keeps
  // the page where it is.
  std::byte* const cur = to.current == current_ && to.cur > cur_ ? cur_ : to.cur;
  peak_ = peak();
  page_supply* const m = memory_;
  if (m != nullptr && peak_ > m->stats.peak_used)
    m->stats.peak_used = peak_;
  block* const newer = blocks_;
  [[maybe_unused]] std::byte* const dropped_end = to.current == current_ ? cur_ : nullptr;
  blocks_ = stop;
  current_ = to.current;
  cur_ = cur;
  end_ = current_ != nullptr ? end_of(current_, fast_align) : empty_;
  retired_ = to.retired;
  // What the page handed out after `to`: up to where it was, or all of it when another page
  // has become current since. Last: `to` may be there.
  vtr::fill_returned(cur,
                     static_cast<std::size_t>((dropped_end != nullptr ? dropped_end : end_) - cur));
  // Nothing taken since `to` (a mark and rewind within the current page, the common case):
  // nothing goes back.
  if (newer != stop)
    give_back_all(newer, stop, m); // no field of the arena is touched from here
}

void arena::release() noexcept {
  // One heap page that becomes the spare (a request's common end on the hosts) first.
  block* const newest = blocks_;
  page_supply* const memory = memory_;
  if (newest != nullptr && newest->next == nullptr && newest->ctx == heap_page &&
      memory->keep_spare && memory->spare.page == nullptr) [[likely]] {
    peak_ = peak();
    arena_stats& stats = memory->stats;
    if (peak_ > stats.peak_used)
      stats.peak_used = peak_;
    ++stats.arenas;
    ++stats.pages_given;
    spare_page& spare = memory->spare;
    spare.page = newest;
    spare.bytes = newest->bytes;
    spare.give = memory->give;
    spare.ctx = memory->ctx;
    blocks_ = current_ = nullptr;
    cur_ = end_ = empty_;
    retired_ = 0;
    fill_room(newest); // no field of the arena is touched from here
    return;
  }
  peak_ = peak();
  if (memory != nullptr && peak_ > memory->stats.peak_used)
    memory->stats.peak_used = peak_;
  if (newest != nullptr && newest->next == nullptr) {
    // A caller's room alone (a scratch arena's common end): emptied in place. It is current
    // and nothing was retired, as no other block was ever taken.
    if (newest->release == &keep_room) {
      cur_ = room_of(newest, header_bytes);
      fill_room(newest);
      return;
    }
    ++memory->stats.arenas; // one block from the memory: a pool page, a run
    blocks_ = current_ = nullptr;
    cur_ = end_ = empty_;
    retired_ = 0;
    return give_back(newest, memory); // no field of the arena is touched from here
  }
  // A caller's room is the oldest block, and stays.
  block* room = nullptr;
  for (block* b = newest; b != nullptr; b = b->next)
    if (b->next == nullptr && b->release == &keep_room)
      room = b;
  retired_ = 0;
  if (room != nullptr) {
    blocks_ = current_ = room;
    cur_ = room_of(room, header_bytes);
    end_ = end_of(room, fast_align);
    fill_room(room);
  } else {
    blocks_ = current_ = nullptr;
    cur_ = end_ = empty_;
  }
  if (newest == room)
    return;
  ++memory->stats.arenas;
  give_back_all(newest, room, memory); // no field of the arena is touched from here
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
