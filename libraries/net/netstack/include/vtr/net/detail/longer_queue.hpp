// What a UDP socket holds beyond the places in its slot, once its program has asked for more
// (udp_socket::hold_datagrams): blocks of memory from an allocator, taken as datagrams come
// and given back as they are read. The slot reaches it through four functions, so a stack
// on which nobody asks links none of this.
//
// The bytes of a datagram are copied into the block, and the frame that it came in is free
// again at once. So the network card's frames cannot run out here, and all that a queue
// holds is in its blocks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>

namespace vtr::net::detail {

// A received datagram that waits for its reader.
struct datagram {
  vtr::lease frame; // active region is the payload
  io::ipv4_endpoint source{};
  io::ipv4_address destination{};
  // An IPv6 datagram: its addresses are in the headroom just before the payload (in
  // padding: no cost).
  bool v6 = false;
};
// The bytes of these two addresses (stack_udp6.cpp writes and reads them).
inline constexpr std::uint32_t addresses_before = 32;

// The datagrams that came after those in the slot, which is full while there are any here.
struct longer_queue {
  bool (*add)(longer_queue&,
              const datagram&) noexcept;           // false: `most` are here, or memory is short
  bool (*next)(longer_queue&, datagram&) noexcept; // moves the oldest out; false: none
  void (*rest)(longer_queue&) noexcept;            // the slot is empty: gives its last blocks back
  void (*end)(longer_queue&) noexcept;             // the same, and destroys it
  std::size_t most = 0;                            // the socket's hold_datagrams sets it
};

// Whether `source` has room for others: 64 KiB in runs of each size from a page to 64 KiB. What
// others need (frames for the network card, buffers of connections, coroutine frames) are runs of
// these sizes, and a page heap does not cut a free run into smaller ones, so one large run says
// nothing of them. A request for more than 64 KiB is not looked after.
//
// It takes the runs of one size and gives them back, then those of the next. In a page heap each
// stays a run of its size: so some 320 KiB in all lie ready for others and serve no larger
// request, and each check after the first finds them again.
//
// While it holds the 64 KiB of one size, another core that asks for that size can be refused
// though they come back a moment later. That needs a machine whose memory is all but out, and is
// answered as memory that is out: a frame is lost, as on the way it can be, a SYN
// gets a cookie or is dropped and comes again, an open ends with no_buffer_space, a coroutine
// frame throws. A queue that was refused does not check again before its program reads, so a
// flood cannot make that moment last.
template <alloc::allocator A>
bool room_for_others(A& source) noexcept {
  constexpr std::size_t each = 64 * 1024;
  struct run {
    run* next;
  };
  bool enough = true;
  for (std::size_t bytes = alloc::page_bytes; bytes <= each && enough; bytes *= 2) {
    run* taken = nullptr;
    for (std::size_t left = each; left != 0 && enough; left -= bytes) {
      void* const got = source.allocate(bytes, alloc::page_bytes);
      if (got != nullptr)
        taken = ::new (got) run{taken};
      else
        enough = false;
    }
    while (taken != nullptr)
      source.deallocate(std::exchange(taken, taken->next), bytes, alloc::page_bytes);
  }
  return enough;
}

// Over the pages of `A`. After each block that any of them takes there is room for others: so
// for all queues of a machine together, whatever their number, their stack and their core.
template <alloc::allocator A>
class paged_queue : public longer_queue {
public:
  // A block, unless one datagram needs more: some 20 datagrams of an Ethernet frame's length.
  static constexpr std::size_t block_bytes = 32 * 1024;

  explicit paged_queue(A source) noexcept
      : longer_queue{&add_to, &next_of, &rest_of, &end_of}, source_(source) {}
  // One in memory from `source`, which `end` gives back; null without memory.
  static paged_queue* make(A source) noexcept { return alloc::create<paged_queue>(source, source); }

private:
  // Before each datagram in a block; its addresses (IPv6) and its payload follow.
  struct kept {
    io::ipv4_endpoint source;
    io::ipv4_address destination;
    std::uint32_t before, size; // the bytes of the addresses, and of the payload
  };
  // The start of a run of `bytes`. Its offsets count from here: [first, used) are the datagrams
  // that no slot has taken yet.
  struct block {
    paged_queue* home;
    block* next;
    std::uint32_t bytes, first, used;
    std::uint32_t unread; // the datagrams that are here, or in a slot whose lease is of this block
    [[nodiscard]] std::byte* at(std::uint32_t offset) noexcept {
      return reinterpret_cast<std::byte*>(this) + offset;
    }
  };
  static constexpr std::uint32_t begin = alloc::align_up(sizeof(block), alignof(kept));
  static constexpr std::uint32_t room_of(std::size_t bytes) noexcept {
    return static_cast<std::uint32_t>(alloc::align_up(sizeof(kept) + bytes, alignof(kept)));
  }

  static bool add_to(longer_queue& base, const datagram& more) noexcept {
    auto& self = static_cast<paged_queue&>(base);
    if (self.count_ >= self.most)
      return false;
    const auto payload = more.frame.bytes();
    const std::uint32_t before = more.v6 ? addresses_before : 0;
    const std::uint32_t room = room_of(before + payload.size());
    if ((self.newest_ == nullptr || self.newest_->bytes - self.newest_->used < room) &&
        !self.take_block(room))
      return false;
    block& into = *self.newest_;
    std::byte* const place = into.at(into.used);
    ::new (place)
        kept{more.source, more.destination, before, static_cast<std::uint32_t>(payload.size())};
    std::memcpy(place + sizeof(kept), payload.data() - before, before + payload.size());
    into.used += room;
    ++into.unread;
    ++self.count_;
    return true;
  }
  static bool next_of(longer_queue& base, datagram& out) noexcept {
    auto& self = static_cast<paged_queue&>(base);
    self.refused_ = false; // the program reads
    if (self.count_ == 0)
      return false;
    while (self.moving_->first == self.moving_->used)
      self.moving_ = self.moving_->next;
    block& from = *self.moving_;
    std::byte* const place = from.at(from.first);
    const kept& its = *std::launder(reinterpret_cast<const kept*>(place));
    out.frame = vtr::lease(place + sizeof(kept), its.before + its.size, &was_read, &from);
    out.frame.set_region(its.before, its.size);
    out.source = its.source;
    out.destination = its.destination;
    out.v6 = its.before != 0;
    from.first += room_of(its.before + its.size);
    --self.count_;
    return true;
  }
  static void rest_of(longer_queue& base) noexcept {
    auto& self = static_cast<paged_queue&>(base);
    if (self.newest_ == nullptr)
      return;
    VTR_ASSERT(self.oldest_ == self.newest_ && self.newest_->unread == 0);
    self.drop_block();
    if (block* const spare = std::exchange(self.spare_, nullptr))
      self.source_.deallocate(spare, block_bytes, alloc::page_bytes);
  }
  static void end_of(longer_queue& base) noexcept {
    rest_of(base);
    auto& self = static_cast<paged_queue&>(base);
    A source = self.source_;
    alloc::destroy(source, &self);
  }

  // A slot has dropped the oldest datagram, which was in the block `context`: the oldest block.
  static void was_read(void* context, std::byte*) noexcept {
    block& from = *static_cast<block*>(context);
    if (--from.unread == 0 && &from != from.home->newest_) // the newest has room for more
      from.home->drop_block();
  }

  // Makes one the newest, with room for `room` bytes; false without memory for it and others.
  bool take_block(std::uint32_t room) noexcept {
    const std::size_t bytes = begin + room > block_bytes ? begin + room : block_bytes;
    void* got = bytes == block_bytes ? std::exchange(spare_, nullptr) : nullptr;
    if (got == nullptr) {
      if (refused_)
        return false;
      refused_ = true;
      got = source_.allocate(bytes, alloc::page_bytes);
      if (got == nullptr)
        return false;
      if (!room_for_others(source_)) {
        source_.deallocate(got, bytes, alloc::page_bytes);
        return false;
      }
      refused_ = false;
    }
    block* const made =
        ::new (got) block{this, nullptr, static_cast<std::uint32_t>(bytes), begin, begin, 0};
    block* const last = std::exchange(newest_, made);
    if (last == nullptr) {
      oldest_ = moving_ = made;
      return true;
    }
    last->next = made;
    if (last->unread == 0) // all of it was read while it was the newest
      drop_block();
    return true;
  }
  // Takes the oldest out, of which nothing is unread, and gives it back. One is kept for the next
  // take_block: a reader that stays just behind goes through a block for every few datagrams.
  void drop_block() noexcept {
    block* const gone = oldest_;
    oldest_ = gone->next;
    if (oldest_ == nullptr)
      newest_ = nullptr;
    if (moving_ == gone)
      moving_ = oldest_;
    if (spare_ == nullptr && gone->bytes == block_bytes)
      spare_ = gone;
    else
      source_.deallocate(gone, gone->bytes, alloc::page_bytes);
  }

  std::size_t count_ = 0; // that no slot has taken yet
  block *oldest_ = nullptr, *newest_ = nullptr;
  block* moving_ = nullptr; // the one that the next datagram comes from, or one before it
  block* spare_ = nullptr;  // an empty one, only while there is a newest
  // No memory for a block when it was last asked for. Until the program reads nobody asks again:
  // a flood would pay the whole check for each datagram that is dropped.
  bool refused_ = false;
  [[no_unique_address]] A source_;
};

} // namespace vtr::net::detail
