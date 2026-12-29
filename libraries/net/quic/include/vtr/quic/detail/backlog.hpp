// What came to a server's socket while the server worked, taken out of the system's hands. The
// system holds a fixed number of bytes and counts some hundred octets of its own for each
// datagram, so of 40,000 clients that say goodbye at once it loses a third, and their
// connections stay until they time out. Here a datagram takes its size and that of a head.
//
// A chain of blocks from the page heap, filled at one end and emptied at the other, in the
// order of arrival. It grows as datagrams come, up to most_blocks, and keeps one block when it
// is empty. When it is full the driver takes nothing more: the system holds what comes then,
// and loses what finds no room there, the newest, which it alone counts (on Linux `drops` in
// /proc/net/udp6). A datagram that finds no memory here is dropped too, and counted in
// driver_stats::no_buffer.
//
// No timer belongs to it. The driver looks between two turns, when it has worked for
// between_looks since it was last at the socket. For quic::driver only.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <type_traits>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/waiting.hpp>
#include <vtr/time/time.hpp>

namespace vtr::quic::detail {

// In a driver whose socket cannot hand out what waits.
struct no_backlog {};

// Pages: where the blocks come from, alloc::pages but in tests.
template <io::waiting_datagram_socket Socket, class Pages = alloc::pages>
class backlog {
public:
  using endpoint_type = typename Socket::endpoint_type;
  static constexpr std::size_t block_bytes = std::size_t{32} * 1024;
  // 8 MiB: about a hundred thousand goodbyes, or 6,000 full datagrams.
  static constexpr std::size_t most_blocks = 256;
  // A system's buffer of 200 KiB, a usual default, takes about as long to fill with full
  // datagrams at 10 Gbit/s.
  static constexpr time::duration between_looks = time::microseconds(100);
  // So many datagrams from here before the driver waits at the socket once, so that the
  // executor's other tasks run.
  static constexpr unsigned most_in_a_row = 16;
  // So many at most for one look, or who is ready would wait long while strangers send.
  static constexpr unsigned most_calls = 16, most_at_once = 16;

  backlog() noexcept = default;
  backlog(const backlog&) = delete;
  backlog& operator=(const backlog&) = delete;
  ~backlog() {
    while (first_ != nullptr)
      drop_first();
    if (stage_ != nullptr)
      Pages{}.deallocate(stage_, block_bytes);
  }

  [[nodiscard]] bool empty() const noexcept { return first_ == nullptr || first_->empty(); }

  // The driver is at the socket now; what it does from the next look_due() on is work.
  void at_socket() noexcept { at_socket_ = true; }
  // Whether it has worked for between_looks. `now` is the present.
  [[nodiscard]] bool look_due(time::instant now) noexcept {
    if (at_socket_) {
      at_socket_ = false;
      since_ = now;
    }
    return now - since_ >= between_looks;
  }
  // Whether the next datagram may come from here (most_in_a_row).
  [[nodiscard]] bool may_give() noexcept {
    if (in_a_row_ == most_in_a_row) {
      in_a_row_ = 0;
      return false;
    }
    ++in_a_row_;
    return true;
  }

  // Takes what waits at the socket. `largest`: the octets of the longest datagram that is not
  // cut. `stats` are the driver's: all are counted as they come, and those that were cut or
  // found no memory are dropped.
  template <class Stats>
  void take(Socket& socket, std::size_t largest, Stats& stats) noexcept {
    at_socket();
    if (largest == 0 || largest > block_bytes / 2)
      return;
    if (stage_ == nullptr)
      stage_ = static_cast<std::byte*>(Pages{}.allocate(block_bytes));
    if (stage_ == nullptr)
      return; // the system goes on holding them
    const std::size_t rooms = std::min<std::size_t>(most_at_once, block_bytes / largest);
    std::array<io::waiting_datagram<endpoint_type>, most_at_once> into{};
    for (std::size_t i = 0; i < rooms; ++i)
      into[i].room = {stage_ + i * largest, largest};
    bool more = true;
    for (unsigned calls = 0; more && calls < most_calls && blocks_ < most_blocks; ++calls) {
      const std::size_t came = socket.receive_waiting(std::span(into).first(rooms));
      more = came == rooms;
      stats.datagrams_in += came;
      for (std::size_t i = 0; i < came; ++i) {
        if (into[i].truncated) {
          ++stats.truncated;
        } else if (!put(into[i].source, into[i].room.first(into[i].size))) {
          ++stats.no_buffer;
          more = false; // the system goes on holding the others
        }
      }
    }
  }

  // Puts a datagram of at most half a block behind the others; false without memory for it.
  bool put(const endpoint_type& source, std::span<const std::byte> octets) noexcept {
    const head before{source, static_cast<std::uint32_t>(octets.size())};
    const std::size_t size = sizeof before + octets.size();
    if (last_ == nullptr || block_bytes - sizeof(block) - last_->to < size) {
      void* const at = Pages{}.allocate(block_bytes);
      if (at == nullptr)
        return false;
      auto* const added = ::new (at) block{};
      (last_ != nullptr ? last_->next : first_) = added;
      last_ = added;
      ++blocks_;
    }
    std::byte* const to = bytes_of(last_) + last_->to;
    __builtin_memcpy(to, &before, sizeof before);
    if (!octets.empty())
      __builtin_memcpy(to + sizeof before, octets.data(), octets.size());
    last_->to += static_cast<std::uint32_t>(size);
    return true;
  }

  // Moves the oldest, which there is, into `buffer`, which is empty and has room for `largest`.
  // Returns who sent it.
  endpoint_type pop(vtr::lease& buffer) noexcept {
    head before;
    const std::byte* const from = bytes_of(first_) + first_->from;
    __builtin_memcpy(&before, from, sizeof before);
    const auto to = buffer.append(before.size);
    if (before.size != 0)
      __builtin_memcpy(to.data(), from + sizeof before, before.size);
    first_->from += static_cast<std::uint32_t>(sizeof before) + before.size;
    if (first_->empty()) {
      if (first_ != last_)
        drop_first();
      else
        first_->from = first_->to = 0;
    }
    return before.source;
  }

private:
  // Before each datagram's octets, at any alignment.
  struct head {
    endpoint_type source;
    std::uint32_t size;
  };
  static_assert(std::is_trivially_copyable_v<head>);
  // The start of a block. The datagrams are the bytes `from` to `to` of what follows it. A
  // block without any is the only one, and begins anew: `from` and `to` are 0.
  struct block {
    block* next = nullptr;
    std::uint32_t from = 0, to = 0;
    [[nodiscard]] bool empty() const noexcept { return from == to; }
  };
  static std::byte* bytes_of(block* of) noexcept { return reinterpret_cast<std::byte*>(of + 1); }
  void drop_first() noexcept {
    block* const gone = first_;
    first_ = gone->next;
    if (first_ == nullptr)
      last_ = nullptr;
    --blocks_;
    Pages{}.deallocate(gone, block_bytes);
  }

  block* first_ = nullptr; // null until the first datagram
  block* last_ = nullptr;
  std::size_t blocks_ = 0;
  std::byte* stage_ = nullptr; // where the system writes them, from the first take() on
  time::instant since_{};      // when the driver was last at the socket
  bool at_socket_ = true;      // it still is: the next look_due() sets since_
  unsigned in_a_row_ = 0;      // given since the driver last waited at the socket
};

// The backlog of a driver over this socket: none, unless the socket hands out what waits.
template <class Socket>
struct backlog_of {
  using type = no_backlog;
};
template <io::waiting_datagram_socket Socket>
struct backlog_of<Socket> {
  using type = backlog<Socket>;
};

} // namespace vtr::quic::detail
