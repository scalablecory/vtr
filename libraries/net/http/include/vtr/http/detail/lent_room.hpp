// Who owns a connection's buffer while a read writes into its spare room (http::connection).
//
// The front of the buffer is the request that a handler has, so such a read can't take the whole
// lease. But who destroys a waiting read only abandons it: the system may write until the read has
// ended (io/concepts.hpp). So the lease that the read gets has an owner that lives as long as the
// read does, in a block of its own. When the connection goes first, the buffer goes to that owner,
// and both go back when the system returns the read's lease.
//
// The same block can have a small room of its own. A connection that is quiet waits with that one
// in place of its buffer, which goes back to its pool (rest).
#pragma once

#include <cstddef>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::http::detail {

// The spare room of `in`, lent to one read at a time (asserted). `in` outlives this; `memory`, and
// the pool of `in`, outlive the reads too. The owner's block is taken from `memory` at the first
// read, or when the connection rests, and serves all of them. `Small` is the size of the small
// room, 0 for none.
template <alloc::allocation_source Memory, std::size_t Small = 0>
class lent_room {
  using source =
      std::conditional_t<alloc::is_stateless<Memory>, Memory, alloc::allocator_ref<Memory>>;
  struct small_room {
    std::byte bytes[Small == 0 ? 1 : Small];
  };
  struct no_room {};

  struct owner {
    [[no_unique_address]] source from;
    vtr::lease buffer{}; // the connection's, once that has gone
    bool lent = false;   // a read has the room, or somebody the small one
    bool alone = false;  // the connection has gone
    [[no_unique_address]] std::conditional_t<Small == 0, no_room, small_room> small;

    explicit owner(source memory) noexcept : from(memory) {} // (`small` stays as it is)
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
  // No read gets the room any more. `in` is empty after it when a read still has the room. The
  // small room stays with who has it, `in` or a read, and takes the block along.
  void leave() noexcept {
    const bool small = resting();
    owner* const gone = std::exchange(owner_, nullptr);
    if (gone == nullptr)
      return;
    if (gone->lent) {
      if (!small)
        gone->buffer = std::move(*in_);
      gone->alone = true;
    } else {
      gone->release();
    }
  }

  // Takes the owner's block, unless it is there. Throws: out_of_space (no_space), as who is
  // refused a frame.
  void reserve() {
    if (!has_block()) [[unlikely]]
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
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

  // The buffer goes back to its pool, and `in` is the small room from here on, until it is given
  // another lease. What the buffer held is lost. False, with nothing changed, when a read still has
  // the room, or the buffer is the smaller one. Panics when there is no memory for the block.
  bool rest() noexcept
    requires(Small != 0)
  {
    if (lent() || in_->capacity() < Small)
      return false;
    if (!has_block()) [[unlikely]]
      vtr::panic("http: out of memory for a quiet connection");
    owner_->lent = true;
    *in_ = vtr::lease::lend(std::span<std::byte>(owner_->small.bytes), *owner_);
    return true;
  }
  // Whether `in` is the small room.
  [[nodiscard]] bool resting() const noexcept {
    if constexpr (Small != 0)
      return owner_ != nullptr && in_->bytes().data() == owner_->small.bytes;
    else
      return false;
  }

private:
  // Whether there is a block, taken now if need be.
  bool has_block() noexcept {
    if (owner_ != nullptr) [[likely]]
      return true;
    void* const block = from_.allocate(sizeof(owner), alignof(owner));
    if (block == nullptr) [[unlikely]]
      return false;
    owner_ = ::new (block) owner(from_);
    return true;
  }

  [[no_unique_address]] source from_;
  vtr::lease* in_;
  owner* owner_ = nullptr;
};

} // namespace vtr::http::detail
