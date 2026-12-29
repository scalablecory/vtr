// Where the server's bytes lie: blocks that the connection which reads into them shares with the
// answers that look into them. The last one to let go gives a block back, so an answer stays
// good when its connection, or its database, is gone.
//
// block and receive_buffer are mirrored in libraries/net/memcached/include/vtr/memcached/detail/
// buffers.hpp, where an answer lies in one block: change both.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/postgres/message.hpp>

namespace vtr::postgres::detail {

// The head of a piece of memory; the bytes lie behind it.
struct block {
  // Of a usual one with its head: the largest that comes from a bucket without a remainder that
  // most answers would leave empty.
  static constexpr std::size_t usual = 16384;

  std::size_t room;        // bytes behind the head
  std::size_t end = 0;     // of its whole messages, set when the connection goes on in `next`
  block* next = nullptr;   // not owned: only who shares both looks at it
  std::uint32_t users = 1; // the connection, and answers

  explicit block(std::size_t bytes) noexcept : room(bytes) {}
  [[nodiscard]] std::byte* bytes() noexcept { return reinterpret_cast<std::byte*>(this + 1); }

  // With room for `least` bytes; null without memory.
  static block* make(std::size_t least) noexcept {
    const std::size_t room = std::max(least, usual - sizeof(block));
    void* const at = alloc::default_pool::allocate(sizeof(block) + room);
    return at == nullptr ? nullptr : ::new (at) block(room);
  }
  block* share() noexcept {
    ++users;
    return this;
  }
  void let_go() noexcept {
    if (--users == 0)
      alloc::default_pool::deallocate(this, sizeof(block) + room);
  }
};

// A share of the blocks from `first` to `last`, which follow each other. Moves; a moved-from one
// has none.
class shared_blocks {
public:
  shared_blocks() noexcept = default;
  shared_blocks(shared_blocks&& from) noexcept
      : first_(std::exchange(from.first_, nullptr)), last_(std::exchange(from.last_, nullptr)) {}
  shared_blocks& operator=(shared_blocks&& from) noexcept {
    shared_blocks old(std::move(*this));
    first_ = std::exchange(from.first_, nullptr);
    last_ = std::exchange(from.last_, nullptr);
    return *this;
  }
  ~shared_blocks() {
    for (block* at = first_; at != nullptr;) {
      block* const next = at == last_ ? nullptr : at->next;
      at->let_go();
      at = next;
    }
  }

  // Takes a share of `one`, which is the last of them or follows it.
  void add(block& one) noexcept {
    if (last_ == &one)
      return;
    last_ = one.share();
    if (first_ == nullptr)
      first_ = last_;
  }
  [[nodiscard]] block* first() const noexcept { return first_; }
  [[nodiscard]] block* last() const noexcept { return last_; }

private:
  block* first_ = nullptr;
  block* last_ = nullptr;
};

// What a connection reads into, and the messages that come out of it.
class receive_buffer {
public:
  receive_buffer() noexcept = default;
  receive_buffer(const receive_buffer&) = delete;
  receive_buffer& operator=(const receive_buffer&) = delete;
  ~receive_buffer() {
    if (now_ != nullptr)
      now_->let_go();
  }

  // Room for the next read, after next() has given all that is there: a new block when this one
  // is nearly full, or too small for the message that has begun. Empty without memory.
  // `changes(from, to)` hears of a new one before the old is let go.
  template <class Changes>
  std::span<std::byte> room(Changes changes) noexcept {
    if (now_ != nullptr && begin_ == end_ && now_->users == 1)
      begin_ = end_ = 0;
    if (now_ == nullptr || now_->room - end_ < least_read || now_->room - begin_ < wants_) {
      block* const more = block::make(std::max(wants_, end_ - begin_ + least_read));
      if (more == nullptr)
        return {};
      if (now_ != nullptr) {
        std::copy(now_->bytes() + begin_, now_->bytes() + end_, more->bytes());
        now_->end = begin_;
        now_->next = more;
        changes(*now_, *more);
        now_->let_go();
      }
      now_ = more;
      end_ -= begin_;
      begin_ = 0;
    }
    return {now_->bytes() + end_, now_->room - end_};
  }
  void came(std::size_t bytes) noexcept { end_ += bytes; }

  // What next() found: a message; or, without a kind, that it is not all there yet.
  struct message {
    char kind = '\0';
    std::span<const std::byte> body = {};
    std::size_t at = 0; // its first byte in block()
  };
  // Nothing: that is no message, or one over `most` bytes.
  std::optional<message> next(std::size_t most) noexcept {
    wants_ = 0;
    if (now_ == nullptr)
      return message{};
    const std::span<const std::byte> all(now_->bytes() + begin_, end_ - begin_);
    const auto head = read_head(all);
    if (!head)
      return message{};
    if (head->size == 0 || head->size > most)
      return std::nullopt;
    if (head->size > all.size()) {
      wants_ = head->size;
      return message{};
    }
    const std::size_t at = begin_;
    begin_ += head->size;
    return message{head->kind, all.subspan(message_head::bytes, head->size - message_head::bytes),
                   at};
  }
  // Where the last message lies.
  [[nodiscard]] block& current() noexcept { return *now_; }

private:
  static constexpr std::size_t least_read = 4096;

  block* now_ = nullptr;
  std::size_t begin_ = 0; // of what next() has not given
  std::size_t end_ = 0;   // of what came
  std::size_t wants_ = 0; // the size of a message that has begun
};

} // namespace vtr::postgres::detail
