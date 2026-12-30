// What a UDP socket holds beyond the places in its slot, once its program has asked for more
// (udp_socket::hold_datagrams): blocks of a page from an allocator, taken as datagrams come
// and given back as they are read. The slot reaches it through three functions, so a stack
// on which nobody asks links none of this.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/buffer/lease.hpp>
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

// The datagrams that came after those in the slot, which is full while there are any here.
struct longer_queue {
  bool (*add)(longer_queue&, datagram&&) noexcept; // false: `most` are here, or memory is short
  bool (*next)(longer_queue&, datagram&) noexcept; // moves the oldest out; false: none
  void (*end)(longer_queue&) noexcept;             // destroys it and what it holds
  std::size_t most = 0;                            // the socket's hold_datagrams sets it
};

// Over the pages of `A`.
template <alloc::allocator A>
class paged_queue : public longer_queue {
public:
  // What must be free besides, for a block to be taken: with little memory, datagrams that
  // wait leave the connections and the network card theirs. A block's datagrams keep less
  // than that, in received frames of 2 KiB.
  static constexpr std::size_t left_free = 256 * 1024;

  explicit paged_queue(A source) noexcept
      : longer_queue{&add_to, &next_of, &end_of}, source_(source) {}
  // One in memory from `source`, which `end` gives back; null without memory.
  static paged_queue* make(A source) noexcept { return alloc::create<paged_queue>(source, source); }

private:
  struct block {
    static constexpr std::size_t places = (alloc::page_bytes - 16) / sizeof(datagram);
    block* next = nullptr;
    std::uint16_t first = 0, end = 0; // the places in use
    datagram held[places];
  };
  static_assert(sizeof(block) <= alloc::page_bytes);

  static bool add_to(longer_queue& base, datagram&& more) noexcept {
    auto& self = static_cast<paged_queue&>(base);
    if (self.count_ >= self.most)
      return false;
    if (self.newest_ == nullptr || self.newest_->end == block::places) {
      block* const made = self.take_block();
      if (made == nullptr)
        return false;
      (self.newest_ != nullptr ? self.newest_->next : self.oldest_) = made;
      self.newest_ = made;
    }
    self.newest_->held[self.newest_->end++] = std::move(more);
    ++self.count_;
    return true;
  }
  static bool next_of(longer_queue& base, datagram& out) noexcept {
    auto& self = static_cast<paged_queue&>(base);
    if (self.count_ == 0)
      return false;
    block* const from = self.oldest_;
    out = std::move(from->held[from->first++]);
    --self.count_;
    if (from->first == from->end) { // all that came into it are read
      self.oldest_ = from->next;
      if (self.oldest_ == nullptr)
        self.newest_ = nullptr;
      alloc::destroy(self.source_, from);
    }
    return true;
  }
  static void end_of(longer_queue& base) noexcept {
    for (datagram gone; next_of(base, gone);)
      gone.frame.reset();
    auto& self = static_cast<paged_queue&>(base);
    A source = self.source_;
    alloc::destroy(source, &self);
  }
  block* take_block() noexcept {
    void* const spare = source_.allocate(left_free, alloc::page_bytes);
    if (spare == nullptr)
      return nullptr;
    block* const made = alloc::create<block>(source_);
    source_.deallocate(spare, left_free, alloc::page_bytes);
    return made;
  }

  std::size_t count_ = 0;
  block *oldest_ = nullptr, *newest_ = nullptr;
  [[no_unique_address]] A source_;
};

} // namespace vtr::net::detail
