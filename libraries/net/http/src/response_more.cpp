// response_more's out-of-line half (response_more.hpp holds the contracts): every function
// here is reached only by a response past its buffer or its inline fields, so each is cold.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>
#include <vtr/http/response_more.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

namespace {

// A buffer of a run, in the store's arena. The arena runs no destructor: the lease is reset
// by hand (clear_part, release) before the block goes back.
struct node {
  node* next;
  vtr::lease buf;
};

// A run of buffers, oldest first; `bytes` is what they hold.
struct run {
  node* first = nullptr;
  node* last = nullptr;
  std::uint64_t bytes = 0;
};

// A field list: `count` of `room` entries at `data`.
struct field_list {
  field* data = nullptr;
  std::uint32_t count = 0, room = 0;
};

void give_back(node* n) noexcept {
  for (; n != nullptr; n = n->next)
    n->buf.reset();
}

} // namespace

// What response_more holds once it holds anything: the arena it lives in (its first block
// holds this), the two field lists and the two runs.
struct response_more::store {
  explicit store(alloc::arena_memory& memory) noexcept : arena(memory) {}
  alloc::arena arena;
  field_list lists[2];
  run runs[2];
};

[[gnu::cold]] bool response_more::make() noexcept {
  if (memory_ == nullptr)
    return false;
  // The store goes into the first block of an arena of its own: built over the memory, then
  // given that block (adopt), so the arena lives in what it holds (arena.hpp's release).
  alloc::arena first(*memory_);
  void* at = first.allocate(sizeof(store), alignof(store));
  if (at == nullptr)
    return false;
  auto* s = ::new (at) store(*memory_);
  s->arena.adopt(first);
  s_ = s;
  return true;
}

[[gnu::cold]] void response_more::release() noexcept {
  store* s = std::exchange(s_, nullptr);
  for (run& r : s->runs)
    give_back(r.first);
  s->arena.release(); // touches nothing of `s` after its first block goes
}

[[gnu::cold]] bool response_more::add(list which, std::span<const field> first,
                                      field entry) noexcept {
  if (s_ == nullptr && !make())
    return false;
  field_list& held = s_->lists[static_cast<std::size_t>(which)];
  const std::size_t have = held.count == 0 ? first.size() : held.count;
  if (have + 1 > held.room) {
    // Doubling: the room stays far below 2^32 entries, whose bytes no memory holds (an
    // entry is two views), so the 32-bit count never wraps.
    const std::size_t entries = std::max<std::size_t>(have + 1, std::size_t{held.room} * 2);
    if (entries > SIZE_MAX / sizeof(field)) // a 32-bit target's bytes would wrap
      return false;
    auto* data = static_cast<field*>(s_->arena.allocate(entries * sizeof(field), alignof(field)));
    if (data == nullptr)
      return false;
    if (held.count != 0)
      std::memcpy(static_cast<void*>(data), held.data, held.count * sizeof(field));
    held.data = data;
    held.room = static_cast<std::uint32_t>(entries);
  }
  if (held.count == 0) {
    for (std::size_t i = 0; i < first.size(); ++i)
      ::new (held.data + i) field{first[i]};
    held.count = static_cast<std::uint32_t>(first.size());
  }
  ::new (held.data + held.count) field{entry};
  ++held.count;
  return true;
}

[[gnu::cold]] std::span<const field> response_more::fields_of(list which) const noexcept {
  const field_list& held = s_->lists[static_cast<std::size_t>(which)];
  return {held.data, held.count};
}

[[gnu::cold]] void response_more::clear_list(list which) noexcept {
  s_->lists[static_cast<std::size_t>(which)].count = 0;
}

[[gnu::cold]] bool response_more::append(part which, std::span<const std::byte> bytes) noexcept {
  if (bytes.empty())
    return true;
  if (buffers_ == nullptr || (s_ == nullptr && !make()))
    return false;
  run& chain = s_->runs[static_cast<std::size_t>(which)];
  const std::size_t room = chain.last != nullptr ? chain.last->buf.tailroom() : 0;
  // The further buffers first, so a refusal leaves the run as it was.
  node* added = nullptr;
  node* added_last = nullptr;
  for (std::size_t got = room; got < bytes.size();) {
    void* at = s_->arena.allocate(sizeof(node), alignof(node));
    vtr::lease buf = at != nullptr ? buffers_->try_acquire(0) : vtr::lease{};
    if (buf.empty() || buf.tailroom() == 0) {
      give_back(added); // the nodes' bytes stay in the arena until reset
      return false;
    }
    got += buf.tailroom();
    node* n = ::new (at) node{nullptr, std::move(buf)};
    (added_last != nullptr ? added_last->next : added) = n;
    added_last = n;
  }
  const std::size_t into_last = std::min(room, bytes.size());
  if (into_last != 0)
    std::memcpy(chain.last->buf.append(static_cast<std::uint32_t>(into_last)).data(), bytes.data(),
                into_last);
  std::size_t at = into_last;
  for (node* n = added; n != nullptr; n = n->next) {
    const std::size_t piece = std::min<std::size_t>(n->buf.tailroom(), bytes.size() - at);
    std::memcpy(n->buf.append(static_cast<std::uint32_t>(piece)).data(), bytes.data() + at, piece);
    at += piece;
  }
  if (added != nullptr) {
    (chain.last != nullptr ? chain.last->next : chain.first) = added;
    chain.last = added_last;
  }
  chain.bytes += bytes.size();
  return true;
}

[[gnu::cold]] std::uint64_t response_more::size_of(part which) const noexcept {
  return s_->runs[static_cast<std::size_t>(which)].bytes;
}

[[gnu::cold]] std::size_t response_more::pieces(part which) const noexcept {
  if (s_ == nullptr)
    return 0;
  std::size_t n = 0;
  for (const node* at = s_->runs[static_cast<std::size_t>(which)].first; at != nullptr;
       at = at->next)
    ++n;
  return n;
}

[[gnu::cold]] vtr::lease response_more::take(part which) noexcept {
  if (s_ == nullptr)
    return {};
  run& r = s_->runs[static_cast<std::size_t>(which)];
  node* n = r.first;
  if (n == nullptr)
    return {};
  r.first = n->next;
  if (r.first == nullptr)
    r.last = nullptr;
  r.bytes -= n->buf.size();
  return std::move(n->buf);
}

[[gnu::cold]] void response_more::clear_part(part which) noexcept {
  run& r = s_->runs[static_cast<std::size_t>(which)];
  give_back(r.first);
  r = {};
}

[[gnu::cold]] vtr::lease detail::next_piece(vtr::lease& first, vtr::lease& second,
                                            response_more& more) noexcept {
  if (vtr::lease piece = more.take(response_more::part::head); !piece.empty())
    return piece;
  if (!first.empty())
    return std::move(first);
  if (vtr::lease piece = more.take(response_more::part::body); !piece.empty())
    return piece;
  return std::move(second);
}

[[gnu::cold]] bool detail::more_sent(const response_more& more) noexcept {
  return more.size(response_more::part::head) == 0 && more.size(response_more::part::body) == 0;
}

[[gnu::cold]] bool detail::last_piece(const vtr::lease& first, const vtr::lease& second,
                                      const response_more& more) noexcept {
  const std::size_t left = std::size_t{!first.empty()} + std::size_t{!second.empty()} +
                           more.pieces(response_more::part::head) +
                           more.pieces(response_more::part::body);
  return left <= 1;
}

[[gnu::cold]] void* response_more::scratch(std::size_t bytes, std::size_t align) noexcept {
  if (s_ == nullptr && !make())
    return nullptr;
  return s_->arena.allocate(bytes, align);
}

} // namespace vtr::http
