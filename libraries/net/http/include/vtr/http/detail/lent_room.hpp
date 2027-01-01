// Who owns a connection's buffer while a read writes into its spare room (http::connection).
//
// The front of the buffer is the request that a handler has, so such a read can't take the whole
// lease. But who destroys a waiting read only abandons it: the system may write until the read has
// ended (io/concepts.hpp). So the lease that the read gets has an owner that lives as long as the
// read does, in a block of its own. When the connection goes first, the buffer goes to that owner,
// and both go back when the system returns the read's lease.
#pragma once

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::http::detail {

// The spare room of `in`, lent to one read at a time (asserted). `in` outlives this; `memory`, and
// the pool of `in`, outlive the reads too. The owner's block is taken from `memory` at the first
// read and serves all of them.
template <alloc::allocation_source Memory>
class lent_room {
  using source =
      std::conditional_t<alloc::is_stateless<Memory>, Memory, alloc::allocator_ref<Memory>>;

  struct owner {
    [[no_unique_address]] source from;
    vtr::lease buffer{}; // the connection's, once that has gone
    bool lent = false;   // a read has the room
    bool alone = false;  // the connection has gone

    void give_back() noexcept {
      lent = false;
      if (alone)
        release();
    }
    void release() noexcept {
      source to = from;
      this->~owner(); // the buffer goes back, when it is here
      alloc::release_to(to, this, sizeof(owner), alignof(owner));
    }
  };

public:
  lent_room(source memory, vtr::lease& in) noexcept : from_(memory), in_(&in) {}
  lent_room(const lent_room&) = delete;
  lent_room& operator=(const lent_room&) = delete;
  ~lent_room() { leave(); }
  // No read gets the room any more. `in` is empty after it when a read still has the room.
  void leave() noexcept {
    owner* const gone = std::exchange(owner_, nullptr);
    if (gone == nullptr)
      return;
    if (gone->lent) {
      gone->buffer = std::move(*in_);
      gone->alone = true;
    } else {
      gone->release();
    }
  }

  // Takes the owner's block, unless it is there. Throws: out_of_space (no_space), as who is
  // refused a frame.
  void reserve() {
    if (owner_ != nullptr) [[likely]]
      return;
    void* const block = from_.allocate(sizeof(owner), alignof(owner));
    if (block == nullptr) [[unlikely]]
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    owner_ = ::new (block) owner{from_};
  }
  // Whether a read has the room. One whose task is gone may have it for good: there is no reading
  // any more then.
  [[nodiscard]] bool lent() const noexcept { return owner_ != nullptr && owner_->lent; }
  // The room, which isn't empty, for one read; after reserve(), and not while it is lent().
  [[nodiscard]] vtr::lease lend() noexcept {
    VTR_ASSERT(owner_ != nullptr && !owner_->lent);
    owner_->lent = true;
    return vtr::lease::lend(in_->spare(), *owner_);
  }

private:
  [[no_unique_address]] source from_;
  vtr::lease* in_;
  owner* owner_ = nullptr;
};

} // namespace vtr::http::detail
