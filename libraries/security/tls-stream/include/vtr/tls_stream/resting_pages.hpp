// A connection in pages of its own, as stream_pages has it, whose large buffers go back while
// nobody sends anything: for a server with very many connections, most of which are quiet. What
// stays is the connection's own object and 2 KiB to begin a record in. Whoever reads the
// stream says when it is quiet (stream_state::rest()).
//
//   struct line {
//     line(tls::two_rooms& rooms, const tls::stream_rooms& first, tcp_stream below)
//         : conn_(config, first.messages), state_(conn_, std::move(below), first.buffers) {
//       state_.hook().use(rooms);
//     }
//     // ... tls::stream_state<conn_type, tcp_stream, alloc::default_pool, tls::resting_hook>
//   };
//   auto* const pages = tls::resting_pages<line>::make(std::move(below));
//   ...
//   tls::resting_pages<line>::free(pages); // after state().quiesce()
//
// Both parts are wiped before they go back, the large one at each pause. Of the large one that is
// `plain`, `messages` if they held anything, and `in` and `out` as far as they were used, so that a
// page that nobody touched stays one that the system never gave. Not wiped is what a transport read
// that failed has left in `in`: records that nobody has opened.
#pragma once

#include <algorithm>
#include <cstddef>
#include <new>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls_stream/input_owner.hpp>
#include <vtr/tls_stream/stream.hpp>

namespace vtr::tls {

// A stream's buffers in two sizes, and the owner of both `in`. It has the large ones, or the small.
class two_rooms : public input_owner {
public:
  // The large ones, which it takes when it has none.
  [[nodiscard]] stream_rooms take() noexcept {
    if (large_ == nullptr)
      large_ = ::new (pages_for(sizeof(large), alignof(large))) large;
    return {
        .buffers = {.in = large_->in, .out = large_->out, .plain = large_->plain, .owner = this},
        .messages = large_->messages};
  }
  // Wipes the large ones and gives them back. The small ones.
  [[nodiscard]] stream_buffers give_back() noexcept {
    free_large();
    return {.in = in_, .out = out_, .plain = plain_, .owner = this};
  }
  // That many bytes of `in`, or of `out`, have been written since the large ones were taken, or
  // some of `messages`.
  void used_in(std::size_t size) noexcept { in_used_ = std::max(in_used_, size); }
  void used_out(std::size_t size) noexcept { out_used_ = std::max(out_used_, size); }
  void used_messages() noexcept { messages_used_ = true; }

protected:
  two_rooms() noexcept {} // (the arrays stay as they are)
  ~two_rooms() = default;
  // (Memory: decision 0295.)
  [[nodiscard]] static void* pages_for(std::size_t size, std::size_t align) noexcept {
    void* const room = alloc::pages::allocate(size, align);
    if (room == nullptr) [[unlikely]]
      vtr::panic("tls: out of memory for a connection");
    return room;
  }
  // Once the stream is gone: wipes all but the `in` that a read has.
  void wipe_unlent() noexcept {
    wipe_large_output();
    crypto::wipe(out_);
    crypto::wipe(plain_);
    if (lent()) // the system may write anywhere in it
      in_used_ = max_record;
  }
  void free_large() noexcept {
    if (large_ == nullptr)
      return;
    wipe_large_output();
    crypto::wipe(std::span(large_->in).first(std::exchange(in_used_, 0)));
    alloc::pages::deallocate(std::exchange(large_, nullptr), sizeof(large), alignof(large));
  }

private:
  // A record as large as they can be, in and out; small writes until they are sealed; and a
  // handshake message of the peer that comes in several records, which a browser's first is today.
  struct large {
    large() noexcept {} // (as above)
    std::byte in[max_record], out[max_record], plain[4096], messages[16384];
  };
  void wipe_large_output() noexcept {
    if (large_ == nullptr)
      return;
    crypto::wipe(std::span(large_->out).first(std::exchange(out_used_, 0)));
    crypto::wipe(large_->plain);
    if (std::exchange(messages_used_, false))
      crypto::wipe(large_->messages);
  }

  large* large_ = nullptr;
  std::size_t in_used_ = 0, out_used_ = 0; // of the large ones, or more
  bool messages_used_ = false;
  // Pages come in powers of two, and a connection has some 4 KiB: `in_` is so large that most
  // requests after a pause come in one read.
  std::byte in_[2048], out_[256], plain_[64];
};

// The pump's hook for a stream_state over `two_rooms`, which outlives it.
class resting_hook {
public:
  void use(two_rooms& rooms) noexcept { rooms_ = &rooms; }
  void sealed(std::size_t, std::size_t) noexcept {}
  void written(std::size_t) noexcept {}
  [[nodiscard]] stream_rooms take() noexcept { return rooms_->take(); }
  [[nodiscard]] stream_buffers give_back() noexcept { return rooms_->give_back(); }
  void used_in(std::size_t size) noexcept { rooms_->used_in(size); }
  void used_out(std::size_t size) noexcept { rooms_->used_out(size); }
  void used_messages() noexcept { rooms_->used_messages(); }

private:
  two_rooms* rooms_ = nullptr;
};
static_assert(rooms_hook<resting_hook>);

// `Inside` is the connection's own class.
template <class Inside>
class resting_pages : two_rooms {
public:
  // `Inside` is made, without a throw, with the rooms, the large ones, and then `args`.
  template <class... Args>
  [[nodiscard]] static resting_pages* make(Args&&... args) noexcept {
    void* const room = pages_for(sizeof(resting_pages), alignof(resting_pages));
    auto* const made = ::new (room) resting_pages;
    ::new (static_cast<void*>(made->inside_))
        Inside(static_cast<two_rooms&>(*made), made->take(), std::forward<Args>(args)...);
    return made;
  }
  // Ends the `Inside`, and wipes it and the buffers, now. An `in` that a read has is wiped when the
  // read ends, on its core, and then the pages go back.
  static void free(resting_pages* one) noexcept {
    one->inside().~Inside();
    crypto::wipe(one->inside_);
    one->wipe_unlent();
    one->when_free([](input_owner* owner) noexcept {
      auto* const all = static_cast<resting_pages*>(static_cast<two_rooms*>(owner));
      all->free_large();
      crypto::wipe(std::span(reinterpret_cast<std::byte*>(all), sizeof(resting_pages)));
      alloc::pages::deallocate(all, sizeof(resting_pages), alignof(resting_pages));
    });
  }
  [[nodiscard]] Inside& inside() noexcept {
    return *std::launder(reinterpret_cast<Inside*>(inside_));
  }

private:
  resting_pages() noexcept {} // (as above)

  alignas(Inside) std::byte inside_[sizeof(Inside)];
};

} // namespace vtr::tls
