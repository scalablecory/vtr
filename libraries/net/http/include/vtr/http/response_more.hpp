// What a response holds beyond its response buffer and its inline fields (decision 0124
// item 1: it grows until memory refuses): the body's further buffers, and those of a head
// that does not fit in front of the body, taken from a buffer pool; and the fields and
// trailers past the inline ones, in an arena of the response's own over an
// alloc::arena_memory. Nothing is taken until the first need, so a response that fits its
// buffer pays a null pointer and a compare.
//
// Not the request's arena: a handler may take that one (request::take_arena) and free it
// before the response is sent. This one lives in its own first block, so the object is
// three pointers, moved by copying them. Its functions are out of line and cold
// (src/response_more.cpp): a server reaches them only past its buffer.
//
// Ownership: one owner, one core; moved, never copied. The buffers go back to their pool as
// take() hands them out (then they are the taker's) or when the response is reset or
// destroyed; the arena's blocks go back at reset or destruction. Pointers it returned
// (fields(), scratch()) stay valid until then.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/http/parser.hpp>

namespace vtr {
class buffer_pool;
} // namespace vtr

namespace vtr::http {

// A response's overflow (see the top of this file).
class response_more {
public:
  // Which field list: a response's added fields, or a streamed response's trailers.
  enum class list : std::uint8_t { fields, trailers };
  // Which run of buffers: the body after the response buffer, or a head sent before it.
  enum class part : std::uint8_t { body, head };

  // Holds nothing and can take nothing: every add and append is refused.
  response_more() noexcept = default;
  // Takes buffers from `buffers` and its arena's blocks from `memory`, which must outlive
  // it; either null refuses growth.
  response_more(vtr::buffer_pool* buffers, alloc::arena_memory* memory) noexcept
      : buffers_(buffers), memory_(memory) {}
  response_more(response_more&& other) noexcept
      : buffers_(other.buffers_), memory_(other.memory_), s_(std::exchange(other.s_, nullptr)) {}
  response_more& operator=(response_more&& other) noexcept {
    if (this != &other) {
      reset();
      buffers_ = other.buffers_;
      memory_ = other.memory_;
      s_ = std::exchange(other.s_, nullptr);
    }
    return *this;
  }
  response_more(const response_more&) = delete;
  response_more& operator=(const response_more&) = delete;
  ~response_more() { reset(); }

  // Gives every buffer and block back; the pool and memory stay, for more.
  void reset() noexcept {
    if (s_ != nullptr) [[unlikely]]
      release();
  }
  // Whether it holds anything (a field list, a buffer or scratch).
  [[nodiscard]] bool holds() const noexcept { return s_ != nullptr; }

  // Appends `entry` to `which`. Its first call copies `first` (the list's inline fields,
  // which stop being the list) in front; the list then lives here, grown by doubling.
  // False, and nothing changed, when the memory refuses.
  [[nodiscard, gnu::cold]] bool add(list which, std::span<const field> first, field entry) noexcept;
  // The list since add() first took it; empty before (or after a clear).
  [[nodiscard]] std::span<const field> fields(list which) const noexcept {
    return s_ == nullptr ? std::span<const field>{} : fields_of(which);
  }
  // Empties a list (its room stays, for the next add).
  void clear(list which) noexcept {
    if (s_ != nullptr)
      clear_list(which);
  }

  // Appends `bytes` to `which`: into the last buffer's room, then into further buffers
  // from the pool. All or nothing: false, with nothing appended, when the pool refuses.
  [[nodiscard, gnu::cold]] bool append(part which, std::span<const std::byte> bytes) noexcept;
  // Bytes appended to `which` and not yet taken.
  [[nodiscard]] std::uint64_t size(part which) const noexcept {
    return s_ == nullptr ? 0 : size_of(which);
  }
  // Buffers of `which` not yet taken.
  [[nodiscard, gnu::cold]] std::size_t pieces(part which) const noexcept;
  // The oldest buffer of `which`, now the caller's; empty when there is none.
  [[nodiscard, gnu::cold]] vtr::lease take(part which) noexcept;
  // Gives back the buffers of `which`.
  void clear(part which) noexcept {
    if (s_ != nullptr)
      clear_part(which);
  }

  // `bytes` of room for the caller's use until reset (a head formatted before it is
  // appended); null when the memory refuses.
  [[nodiscard, gnu::cold]] void* scratch(std::size_t bytes, std::size_t align) noexcept;

  [[nodiscard]] vtr::buffer_pool* buffers() const noexcept { return buffers_; }
  [[nodiscard]] alloc::arena_memory* memory() const noexcept { return memory_; }

private:
  struct store; // src/response_more.cpp
  [[gnu::cold]] bool make() noexcept;
  [[gnu::cold]] void release() noexcept;
  [[gnu::cold]] std::span<const field> fields_of(list which) const noexcept;
  [[gnu::cold]] void clear_list(list which) noexcept;
  [[gnu::cold]] std::uint64_t size_of(part which) const noexcept;
  [[gnu::cold]] void clear_part(part which) noexcept;

  vtr::buffer_pool* buffers_ = nullptr;
  alloc::arena_memory* memory_ = nullptr;
  store* s_ = nullptr; // in its own arena's first block; null until the first need
};

namespace detail {
// The next piece of a buffered response that holds more (http::connection's reply): the
// head's buffers, then `first` (the response buffer), the body's buffers, then `second` (a
// forwarded body); empty when all went. Out of line and cold.
[[gnu::cold]] vtr::lease next_piece(vtr::lease& first, vtr::lease& second,
                                    response_more& more) noexcept;
// Whether `more` has no head or body bytes left to send.
[[gnu::cold]] bool more_sent(const response_more& more) noexcept;
// Whether at most one piece is left of those next_piece hands out.
[[gnu::cold]] bool last_piece(const vtr::lease& first, const vtr::lease& second,
                              const response_more& more) noexcept;
} // namespace detail

} // namespace vtr::http
