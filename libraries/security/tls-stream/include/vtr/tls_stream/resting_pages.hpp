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
// Both parts are wiped before they go back, the large one at each pause.
#pragma once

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
  // The large ones, which it takes when it has none. Panics when there is no memory.
  [[nodiscard]] stream_rooms take() noexcept {
    if (large_ == nullptr && !try_take()) [[unlikely]]
      vtr::panic("tls: out of memory for the buffers of a connection that was quiet");
    return {
        .buffers = {.in = large_->in, .out = large_->out, .plain = large_->plain, .owner = this},
        .messages = large_->messages};
  }
  // Wipes the large ones and gives them back. The small ones.
  [[nodiscard]] stream_buffers give_back() noexcept {
    free_large();
    return {.in = in_, .out = out_, .plain = plain_, .owner = this};
  }

protected:
  two_rooms() noexcept {} // (the arrays stay as they are)
  ~two_rooms() = default;
  // Whether there was memory.
  [[nodiscard]] bool try_take() noexcept {
    void* const room = alloc::pages::allocate(sizeof(large), alignof(large));
    if (room != nullptr)
      large_ = ::new (room) large;
    return room != nullptr;
  }
  void free_large() noexcept {
    if (large_ == nullptr)
      return;
    crypto::wipe(std::span(reinterpret_cast<std::byte*>(large_), sizeof(large)));
    alloc::pages::deallocate(std::exchange(large_, nullptr), sizeof(large), alignof(large));
  }

private:
  // A record as large as they can be, in and out; small writes until they are sealed; and a
  // handshake message of the peer that comes in several records, which a browser's first is today.
  struct large {
    large() noexcept {} // (as above)
    std::byte in[max_record], out[max_record], plain[4096], messages[16384];
  };
  large* large_ = nullptr;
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

private:
  two_rooms* rooms_ = nullptr;
};
static_assert(rooms_hook<resting_hook>);

// `Inside` is the connection's own class.
template <class Inside>
class resting_pages : two_rooms {
public:
  // Null when there is no memory; no argument was moved from then. `Inside` is made, without a
  // throw, with the rooms, the large ones, and then `args`.
  template <class... Args>
  [[nodiscard]] static resting_pages* make(Args&&... args) noexcept {
    void* const room = alloc::pages::allocate(sizeof(resting_pages), alignof(resting_pages));
    if (room == nullptr)
      return nullptr;
    auto* const made = ::new (room) resting_pages;
    if (!made->try_take()) {
      give_pages(made);
      return nullptr;
    }
    ::new (static_cast<void*>(made->inside_))
        Inside(static_cast<two_rooms&>(*made), made->take(), std::forward<Args>(args)...);
    return made;
  }
  // Ends the `Inside` and wipes it, now. The rest is wiped and goes back when no read has an `in`:
  // now, or on the core that ends the read.
  static void free(resting_pages* one) noexcept {
    one->inside().~Inside();
    crypto::wipe(one->inside_);
    one->when_free([](input_owner* owner) noexcept {
      auto* const all = static_cast<resting_pages*>(static_cast<two_rooms*>(owner));
      all->free_large();
      crypto::wipe(std::span(reinterpret_cast<std::byte*>(all), sizeof(resting_pages)));
      give_pages(all);
    });
  }
  [[nodiscard]] Inside& inside() noexcept {
    return *std::launder(reinterpret_cast<Inside*>(inside_));
  }

private:
  resting_pages() noexcept {} // (as above)
  static void give_pages(resting_pages* all) noexcept {
    alloc::pages::deallocate(all, sizeof(resting_pages), alignof(resting_pages));
  }

  alignas(Inside) std::byte inside_[sizeof(Inside)];
};

} // namespace vtr::tls
