// A connection in one block of pages, which goes when the system has let go of it: an object that
// holds the stream and all else, and the stream's `in`, which a transport read may still fill
// when the object is gone (vtr/tls_stream/input_owner.hpp). Nothing is left in the pages of what
// was sent and heard.
//
//   struct line {
//     line(tls::input_owner& owner, std::span<std::byte> in, tcp_stream below);
//     // ... state_(conn_, std::move(below), {.in = in, .out = out_, .plain = plain_,
//     //                                      .owner = &owner})
//   };
//   auto* const pages = tls::stream_pages<line>::make(std::move(below)); // null: no memory
//   pages->inside().state().handshake() ...
//   tls::stream_pages<line>::free(pages); // after state().quiesce()
#pragma once

#include <cstddef>
#include <new>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls_stream/input_owner.hpp>

namespace vtr::tls {

// `Inside` is the connection's own class.
template <class Inside>
class stream_pages : input_owner {
public:
  // Null when there is no memory; no argument was moved from then. `Inside` is made, without a
  // throw, with this owner, `in`, and then `args`.
  template <class... Args>
  [[nodiscard]] static stream_pages* make(Args&&... args) noexcept {
    void* const room = alloc::pages::allocate(sizeof(stream_pages), alignof(stream_pages));
    if (room == nullptr)
      return nullptr;
    auto* const made = ::new (room) stream_pages;
    ::new (static_cast<void*>(made->inside_))
        Inside(static_cast<input_owner&>(*made), std::span<std::byte>(made->in_),
               std::forward<Args>(args)...);
    return made;
  }
  // The block of an `Inside` that was made with `owner`.
  [[nodiscard]] static stream_pages* of(input_owner& owner) noexcept {
    return static_cast<stream_pages*>(&owner);
  }
  // Ends the `Inside` and wipes it, now. `in` is wiped, and the pages go back, when no read has
  // it: now, or on the core that ends the read.
  static void free(stream_pages* one) noexcept {
    one->inside().~Inside();
    crypto::wipe(one->inside_);
    one->when_free([](input_owner* owner) noexcept {
      stream_pages* const all = of(*owner);
      crypto::wipe(all->in_);
      alloc::pages::deallocate(all, sizeof(stream_pages), alignof(stream_pages));
    });
  }
  [[nodiscard]] Inside& inside() noexcept {
    return *std::launder(reinterpret_cast<Inside*>(inside_));
  }

private:
  stream_pages() noexcept {} // (the arrays stay as they are)

  alignas(Inside) std::byte inside_[sizeof(Inside)];
  std::byte in_[max_record];
};

} // namespace vtr::tls
