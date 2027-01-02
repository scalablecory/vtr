// What a tls::stream has received from a transport that gives the receive contract
// (vtr/io/receive_stream.hpp) and its reader has not consumed: unread text, and the part of a
// record that has come. Nothing of a record is text before its tag was checked.
//
// A record that lies whole in one piece below, while no text is unread, is taken as a lease and
// opened where it lies. Everything else goes into one block of the default pool: text first, the
// record behind it, opened there and its text moved up to the text before it. So small records lie
// packed, however many buffers of the transport they came in. The block grows with what has come,
// not with what a header promises, and settle() makes it small, or gives it back, before a wait.
//
// All that held text is wiped when it goes back. Single-threaded, but a lease of take() may end
// anywhere that the transport's may.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/tls/record.hpp>

namespace vtr::tls {

// The text and the part of a record (the header comment).
class received_records {
public:
  received_records() noexcept = default;
  received_records(const received_records&) = delete;
  received_records& operator=(const received_records&) = delete;
  ~received_records() { clear(); }

  // The text that is not consumed; it lies together.
  [[nodiscard]] std::span<const std::byte> text() const noexcept { return {text_, size_}; }
  // Panics when there is less.
  void consume(std::size_t count) noexcept {
    VTR_ASSERT(count <= size_); // more was consumed than data() shows
#ifdef VTR_DEBUG_FILL
    if (count != 0)
      std::memset(text_, 0xdd, count);
#endif
    pass(count);
  }
  // Panics when there is less, and for none.
  [[nodiscard]] inline vtr::lease take(std::size_t count) noexcept;

  // Takes what has come of the next record from `below`, unless it is there already. True when
  // it is whole, or its header is one that is refused: record() then has it.
  template <class Below>
  [[nodiscard]] bool gather(Below& below) noexcept;
  // The bytes of the record that are there.
  [[nodiscard]] std::span<std::byte> record() const noexcept { return {record_, record_size_}; }
  // How long it is, its header included; 0 while less than a header has come.
  [[nodiscard]] std::size_t record_needs() const noexcept { return needs_; }
  // The record was opened: `content`, a part of it, is text now.
  inline void opened(std::span<const std::byte> content) noexcept;
  // It held no text, or nobody will read it.
  inline void dropped() noexcept;

  // For who waits for more: holds no buffer of the transport then, and no block that is much
  // larger than what lies in it.
  inline void settle() noexcept;
  // Whether nothing at all is held: then there is no memory either.
  [[nodiscard]] bool empty() const noexcept { return held() == 0; }
  // The bytes of its block, beside what it has of the transport's.
  [[nodiscard]] std::size_t block_bytes() const noexcept {
    return own_ == nullptr ? 0 : sizeof(block) + own_->capacity;
  }
  void clear() noexcept {
    size_ = 0;
    end_record();
    let_go_of_piece();
    drop(std::exchange(own_, nullptr), nullptr);
  }

private:
  // In front of our own block's bytes. Each lease of take() is a holder, and the stream.
  struct block {
    std::uint32_t capacity; // of the bytes behind this
    std::uint32_t end;      // where the next byte goes
    std::uint32_t used;     // as far as it was ever written, for the wipe
    std::uint32_t holders;

    [[nodiscard]] std::byte* bytes() noexcept { return reinterpret_cast<std::byte*>(this + 1); }
    void ends_at(const std::byte* where) noexcept {
      end = static_cast<std::uint32_t>(where - bytes());
      used = std::max(used, end);
    }
  };
  // A piece of the transport's that leases of take() share with the stream.
  struct shared_piece {
    vtr::lease piece;
    std::uint32_t holders;
  };
  static constexpr std::size_t smallest = 64; // a block, its head included

  // release_fn of take()'s leases, and how the stream lets go of its own.
  static void drop(void* one, std::byte*) noexcept {
    auto* const held = static_cast<block*>(one);
    if (held == nullptr || --held->holders != 0)
      return;
    crypto::wipe(std::span(held->bytes(), held->used));
    alloc::default_pool::deallocate(held, sizeof(block) + held->capacity);
  }
  static void drop_piece(void* one, std::byte*) noexcept {
    auto* const held = static_cast<shared_piece*>(one);
    if (--held->holders != 0)
      return;
    crypto::wipe(held->piece.bytes());
    held->~shared_piece();
    alloc::default_pool::deallocate<sizeof(shared_piece)>(held);
  }
  void let_go_of_piece() noexcept {
    if (shared_ != nullptr) {
      drop_piece(std::exchange(shared_, nullptr), nullptr);
    } else if (piece_) {
      crypto::wipe(piece_.bytes());
      piece_.reset();
    }
  }
  [[nodiscard]] bool in_piece() const noexcept { return shared_ != nullptr || piece_; }
  void pass(std::size_t count) noexcept {
    text_ += count;
    if ((size_ -= count) == 0)
      let_go_if_empty();
  }
  void let_go_if_empty() noexcept {
    if (record_size_ != 0)
      return;
    let_go_of_piece();
    drop(std::exchange(own_, nullptr), nullptr);
  }
  void end_record() noexcept {
    record_size_ = needs_ = 0;
    whole_ = false;
  }
  // The text and the record behind it, which lie together when both are there.
  [[nodiscard]] std::size_t held() const noexcept { return size_ + record_size_; }
  [[nodiscard]] static inline block* make(std::size_t bytes) noexcept;
  // Moves what is held to the front of `into`, which is the block then.
  inline void move_to(block* into) noexcept;
  // Room for `count` bytes more in the block, behind what it holds.
  [[nodiscard]] inline std::byte* room(std::size_t count) noexcept;
  // What lies in a piece of the transport, text or a whole record, goes into a block.
  [[gnu::noinline]] inline void leave_piece() noexcept;

  vtr::lease piece_;               // of the transport, with the record that is or was read there
  shared_piece* shared_ = nullptr; // has it in place of piece_ once a part was taken
  block* own_ = nullptr;
  std::byte* text_ = nullptr;
  std::byte* record_ = nullptr;
  std::size_t size_ = 0, record_size_ = 0, needs_ = 0;
  bool whole_ = false; // record() is for the connection, which may ask for it several times
};

inline vtr::lease received_records::take(std::size_t count) noexcept {
  VTR_ASSERT(count != 0 && count <= size_); // more was taken than data() shows
  const auto n = static_cast<std::uint32_t>(count);
  const bool piece = in_piece();
  if (piece && shared_ == nullptr)
    shared_ = ::new (alloc::default_pool::allocate<sizeof(shared_piece)>())
        shared_piece{std::move(piece_), 1};
  ++(piece ? shared_->holders : own_->holders);
  vtr::lease given =
      piece ? vtr::lease(text_, n, &drop_piece, shared_) : vtr::lease(text_, n, &drop, own_);
  given.commit(n);
  pass(n);
  return given;
}

template <class Below>
bool received_records::gather(Below& below) noexcept {
  if (whole_)
    return true;
  if (held() == 0) {
    const std::span<const std::byte> piece = below.data();
    if (piece.empty())
      return false;
    const auto found = frame_record(piece);
    if (!found || found->size != 0) { // (what is refused is refused by its header)
      piece_ = below.take(found ? found->size : std::min(piece.size(), record_header_size));
      record_ = piece_.bytes().data();
      record_size_ = piece_.size();
      return whole_ = true;
    }
  }
  if (in_piece())
    leave_piece();
  for (;;) {
    const std::span<const std::byte> piece = below.data();
    if (piece.empty())
      return false;
    const std::size_t rest = (needs_ != 0 ? needs_ : record_header_size) - record_size_;
    const std::size_t count = std::min(rest, piece.size());
    // Room for all of it at once when a good part has come.
    std::byte* const to = room((record_size_ + piece.size()) * 4 >= needs_ ? rest : count);
    if (record_size_ == 0)
      record_ = to;
    std::memcpy(to, piece.data(), count);
    own_->ends_at(to + count);
    record_size_ += count;
    below.consume(count);
    if (count != rest)
      continue;
    if (needs_ == 0) {
      const auto found = frame_record(record());
      if (!found)
        return whole_ = true;
      needs_ = record_header_size + found->header.length;
    }
    if (record_size_ == needs_)
      return whole_ = true;
  }
}

inline void received_records::opened(std::span<const std::byte> content) noexcept {
  if (size_ == 0)
    text_ = record_ + (content.data() - record_);
  else
    std::memmove(text_ + size_, content.data(), content.size());
  size_ += content.size();
  if (!in_piece())
    own_->ends_at(text_ + size_);
  end_record();
}

inline void received_records::dropped() noexcept {
  end_record();
  if (size_ == 0)
    let_go_if_empty();
  else
    own_->ends_at(text_ + size_); // (no text is unread beside a record in a piece)
}

inline void received_records::settle() noexcept {
  // (Of a whole record the connection has not read all, and knows where it lies.)
  if (whole_ || empty())
    return;
  if (in_piece())
    leave_piece();
  else if (own_->capacity > 4 * (held() + smallest))
    move_to(make(held() + held() / 2));
}

received_records::block* received_records::make(std::size_t bytes) noexcept {
  const std::size_t all = (sizeof(block) + bytes + smallest - 1) / smallest * smallest;
  return ::new (alloc::default_pool::allocate(all))
      block{static_cast<std::uint32_t>(all - sizeof(block)), 0, 0, 1};
}

inline void received_records::move_to(block* into) noexcept {
  const std::size_t all = held();
  if (all != 0)
    std::memmove(into->bytes(), size_ != 0 ? text_ : record_, all);
  into->ends_at(into->bytes() + all);
  text_ = into->bytes();
  record_ = text_ + size_;
  if (into != own_)
    drop(std::exchange(own_, into), nullptr);
}

inline std::byte* received_records::room(std::size_t count) noexcept {
  const std::size_t all = held();
  if (own_ == nullptr || own_->capacity - own_->end < count) {
    // What was consumed in front makes room when it is as much as has to move: then no byte
    // moves more often than others were consumed. Not under a lease of take().
    if (own_ != nullptr && own_->holders == 1 && own_->end - all >= all &&
        own_->capacity - all >= count)
      move_to(own_);
    else
      move_to(make(all + std::max(count, all / 2)));
  }
  return own_->bytes() + own_->end;
}

void received_records::leave_piece() noexcept {
  move_to(make(held() + held() / 2));
  let_go_of_piece();
}

} // namespace vtr::tls
