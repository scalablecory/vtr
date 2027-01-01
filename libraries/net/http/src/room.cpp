// room.hpp's out-of-line half: the marks of a room, the counts at its front, and the list of
// written pieces. A program whose handlers take no room links none of it.
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <vtr/arena/arena.hpp>
#include <vtr/http/room.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

namespace detail {

// --- the marks ------------------------------------------------------------------------------

bool room_block::is_written(std::uint32_t from, std::uint32_t to) const noexcept {
  for (std::uint32_t i = 0; i < stretches && from != to; ++i) // no bytes are never written
    if (from < written[i].to && written[i].from < to)
      return true;
  return false;
}

void room_block::mark(std::uint32_t from, std::uint32_t to) noexcept {
  stretch all[most_stretches + 1];
  std::uint32_t count = 0, at = 0;
  while (at < stretches && written[at].from < from)
    all[count++] = written[at++];
  all[count++] = {from, to};
  while (at < stretches)
    all[count++] = written[at++];
  const auto take_out = [&](std::uint32_t i) {
    std::copy(all + i + 1, all + count, all + i);
    --count;
  };
  for (std::uint32_t i = 0; i + 1 < count;) {
    if (all[i].to == all[i + 1].from) { // they touch: one
      all[i + 1].from = all[i].from;
      take_out(i);
    } else {
      ++i;
    }
  }
  if (count > most_stretches) {
    const auto shorter = [](const stretch& a, const stretch& b) {
      return a.to - a.from < b.to - b.from;
    };
    take_out(static_cast<std::uint32_t>(std::min_element(all, all + count, shorter) - all));
  }
  std::copy(all, all + count, written);
  stretches = count;
}

void room_block::forget(std::uint32_t from) noexcept {
  const stretch* const kept =
      std::find_if(written, written + stretches, [from](const stretch& s) { return s.to > from; });
  stretches = static_cast<std::uint32_t>(
      std::copy(kept, static_cast<const stretch*>(written) + stretches, written) - written);
}

void room_block::drop() noexcept {
  if (--holders != 0)
    return;
  if (of != nullptr) {
    (before != nullptr ? before->next : of->blocks_) = next;
    if (next != nullptr)
      next->before = before;
  }
  const vtr::lease::raw memory = buffer; // this block lies in it
  if (memory.release != nullptr)
    memory.release(memory.ctx, memory.storage);
}

namespace {

#ifdef VTR_DEBUG_FILL
std::uint32_t sum_of(std::span<const std::byte> bytes) noexcept {
  std::uint32_t sum = 0;
  for (const std::byte b : bytes)
    sum += static_cast<std::uint32_t>(b) + 1;
  return sum;
}
// What the byte at `at` holds in a new room. It hangs on the address, so nobody outside can send
// bytes that look like it: a peer whose bytes are copied into a room must not stop the program.
std::byte unfilled(const std::byte* at) noexcept {
  const auto address = reinterpret_cast<std::uintptr_t>(at);
  std::uint64_t word = (address / 8 + 1) * 0x9e3779b97f4a7c15u; // splitmix64's
  word = (word ^ word >> 30) * 0xbf58476d1ce4e5b9u;
  word = (word ^ word >> 27) * 0x94d049bb133111ebu;
  word ^= word >> 31;
  return static_cast<std::byte>(word >> address % 8 * 8);
}
// Whether it ends in what a new room is filled with: longer than what was written into it.
bool ends_unfilled(std::span<const std::byte> bytes) noexcept {
  constexpr std::size_t run = 8;
  return bytes.size() >= run &&
         std::ranges::all_of(bytes.last(run), [](const std::byte& b) { return b == unfilled(&b); });
}
#endif

} // namespace

// --- the list -------------------------------------------------------------------------------

struct room_list::piece {
  vtr::lease bytes; // of its room's whole memory, the region the piece
#ifdef VTR_DEBUG_FILL
  std::uint32_t sum = 0;
#endif
};

room_list& room_list::operator=(room_list&& other) noexcept {
  VTR_ASSERT(other.table_ == nullptr && other.blocks_ == nullptr);
  clear();
  memory_ = other.memory_;
  first_ = held_ = reads_ = 0;
  due_ = closed_ = abandoned_ = false;
  return *this;
}

void room_list::clear() noexcept {
  close();
  disown();
  if (table_ != nullptr)
    memory_->give(memory_->ctx, table_, places_ * sizeof(piece), alignof(piece));
  table_ = nullptr;
  places_ = 0;
}

room room_list::lend(vtr::lease buffer) noexcept {
  void* at = buffer.storage();
  std::size_t space = buffer.capacity();
  if (std::align(alignof(room_block), sizeof(room_block) + 1, at, space) == nullptr)
    return {};
  auto* block = ::new (at) room_block{};
  block->size = static_cast<std::uint32_t>(space - sizeof(room_block));
  block->of = this;
  block->next = blocks_;
  if (blocks_ != nullptr)
    blocks_->before = block;
  blocks_ = block;
  block->buffer = buffer.detach();
#ifdef VTR_DEBUG_FILL
  for (std::uint32_t i = 0; i < block->size; ++i)
    block->data()[i] = unfilled(block->data() + i);
#endif
  return room(block);
}

bool room_list::claim(slice& s) noexcept {
  if (s.block_ == nullptr)
    vtr::panic("http::slice: written after it was moved from");
  if (s.block_->of == nullptr)
    return false;
  if (s.block_->of != this)
    vtr::panic("http::slice: written to another response");
  const std::uint32_t to = s.from_ + s.size_;
  if (s.block_->is_written(s.from_, to))
    vtr::panic("http::slice: these bytes are written already");
#ifdef VTR_DEBUG_FILL
  if (!s.lent_ && ends_unfilled(s.bytes()))
    vtr::panic("http::slice: longer than what was filled: cut it with first()");
#endif
  if (s.size_ != 0)
    s.block_->mark(s.from_, to);
  return !closed_;
}

bool room_list::grow() noexcept {
  const std::uint32_t places = places_ == 0 ? 8 : places_ * 2;
  void* at = memory_->take(memory_->ctx, places * sizeof(piece), alignof(piece));
  if (at == nullptr)
    return false;
  auto* table = static_cast<piece*>(at);
  for (std::uint32_t i = 0; i < count_; ++i) {
    piece* const old = table_ + (first_ + i) % places_;
    ::new (table + i) piece{std::move(*old)};
    old->~piece();
  }
  if (table_ != nullptr)
    memory_->give(memory_->ctx, table_, places_ * sizeof(piece), alignof(piece));
  table_ = table;
  places_ = places;
  first_ = 0;
  return true;
}

bool room_list::add(slice s, io::write_level level) noexcept {
  room_block* const block = s.block_;
  if (s.size_ != 0) {
    piece* const last = count_ == 0 ? nullptr : &table_[(first_ + count_ - 1) % places_];
    std::byte* const begin = block->data() + s.from_;
    if (last != nullptr && last->bytes.storage() == block->data() &&
        last->bytes.spare().data() == begin) {
      last->bytes.commit(s.size_);
#ifdef VTR_DEBUG_FILL
      last->sum += sum_of(s.bytes());
#endif
    } else {
      if (count_ == places_ && !grow())
        return false;
      vtr::lease bytes(
          block->data(), block->size,
          [](void* of, std::byte*) noexcept {
            auto* const held = static_cast<room_block*>(of);
            if (--held->pieces == 0 && held->of != nullptr)
              held->of->sent_one();
            held->drop();
          },
          block);
      bytes.set_region(s.from_, s.size_);
      ++block->holders;
      if (block->pieces++ == 0)
        ++held_;
      piece* const at = ::new (table_ + (first_ + count_) % places_) piece{std::move(bytes)};
      ++count_;
#ifdef VTR_DEBUG_FILL
      at->sum = sum_of(s.bytes());
#else
      (void)at;
#endif
    }
    bytes_ += s.size_;
  }
  // A buffer's worth goes by itself, as text does: `more` says that more comes, not that a
  // client is to wait for all of it.
  if (level != io::more || bytes_ >= block->size || held_ > 1)
    due_ = true;
  return true;
}

void room_list::pass_over(slice s, io::write_level level, std::uint64_t written) noexcept {
  if (level != io::more || written >= s.block_->size)
    due_ = true;
}

void room_list::look_again() noexcept {
  while (for_going_ != nullptr)
    call_first(for_going_);
}

vtr::lease room_list::take() noexcept {
  piece& oldest = table_[first_];
#ifdef VTR_DEBUG_FILL
  if (sum_of(oldest.bytes.bytes()) != oldest.sum)
    vtr::panic("http::slice: changed after it was written");
#endif
  vtr::lease bytes = std::move(oldest.bytes);
  oldest.~piece();
  first_ = (first_ + 1) % places_;
  --count_;
  bytes_ -= bytes.size();
  return bytes;
}

void room_list::close() noexcept {
  closed_ = true;
  while (count_ != 0) {
    piece& oldest = table_[first_];
    first_ = (first_ + 1) % places_;
    --count_;
    oldest.~piece();
  }
  bytes_ = 0;
  going();
  while (for_room_ != nullptr)
    call_first(for_room_);
}

void room_list::disown() noexcept {
  while (blocks_ != nullptr) {
    room_block* const block = blocks_;
    blocks_ = block->next;
    block->of = nullptr;
    block->next = block->before = nullptr;
  }
  reads_ = 0;
}

void room_list::call_first(room_waiter*& line) noexcept {
  room_waiter* const first = line;
  line = first->next_;
  first->called_ = true;
  if (first->source != nullptr)
    first->source->request_cancel(); // resumes nobody here: the wake is posted
}

void room_list::call_next() noexcept {
  if (for_room_ != nullptr && !full())
    call_first(for_room_);
}

void room_list::sent_one() noexcept {
  --held_;
  ++sent_;
  call_next();
}

room_waiter::room_waiter(room_list& list, room_line line) noexcept : list_(&list), line_(line) {
  room_waiter** end = &list.line(line);
  while (*end != nullptr)
    end = &(*end)->next_;
  *end = this;
}

void room_waiter::again() noexcept {
  VTR_ASSERT(called_);
  called_ = false;
  next_ = std::exchange(list_->line(line_), this);
}

room_waiter::~room_waiter() {
  if (called_) { // out of the line already
    if (line_ == room_line::room)
      list_->call_next();
    return;
  }
  for (room_waiter** at = &list_->line(line_); *at != nullptr; at = &(*at)->next_) {
    if (*at == this) {
      *at = next_;
      return;
    }
  }
}

} // namespace detail

// --- what a handler calls -------------------------------------------------------------------

vtr::lease slice::lease() noexcept {
  if (block_ == nullptr)
    vtr::panic("http::slice: lease() after it was moved from");
  lent_ = true;
  ++block_->holders;
  if (block_->of != nullptr)
    ++block_->of->reads_;
  return {block_->data() + from_, size_,
          [](void* of, std::byte*) noexcept {
            auto* const block = static_cast<detail::room_block*>(of);
            if (block->of != nullptr)
              --block->of->reads_;
            block->drop();
          },
          block_};
}

slice room::slice(std::size_t at, std::size_t count) noexcept {
  if (at > size() || count > size() - at)
    vtr::panic("http::room: a slice past its end");
  if (block_ == nullptr)
    vtr::panic("http::room: a slice of an empty room");
  const auto from = static_cast<std::uint32_t>(from_ + at);
  const auto many = static_cast<std::uint32_t>(count);
  if (block_->is_written(from, from + many))
    vtr::panic("http::room: these bytes are written: consume() them, or take others");
  return {block_, from, many};
}

void room::consume(std::size_t count) noexcept {
  if (count > size())
    vtr::panic("http::room: consume() of more bytes than it has");
  if (count == 0)
    return;
  from_ += static_cast<std::uint32_t>(count);
  block_->forget(from_);
}

} // namespace vtr::http
