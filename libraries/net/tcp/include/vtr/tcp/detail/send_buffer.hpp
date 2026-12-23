// The connection's byte storage: `byte_ring`, a fixed-capacity ring over caller storage
// (the receive ring and the copy side of the send buffer), and `send_buffer`, the queue of
// copied and lent ranges a connection sends from. Included by <vtr/tcp/tcp.hpp>, which
// names the ABI namespace both live in; the bodies are in src/tcp.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#ifndef VTR_TCP_ABI
#error "include <vtr/tcp/tcp.hpp>, not this header"
#endif

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// Fixed-capacity byte ring over caller storage.
class byte_ring {
public:
  byte_ring() noexcept = default;
  explicit byte_ring(std::span<std::byte> storage) noexcept : buf_(storage) {}
  [[nodiscard]] std::size_t capacity() const noexcept { return buf_.size(); }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t free() const noexcept { return buf_.size() - size_; }
  std::size_t push(std::span<const std::byte> d) noexcept;
  // Copies bytes at logical offset `off` (from the head) into `out`; returns bytes copied.
  std::size_t peek(std::size_t off, std::span<std::byte> out) const noexcept;
  // Writes `d` at logical offset `off` beyond the current size (out-of-order data). Does
  // not change size. Bytes past capacity are dropped; returns bytes written.
  std::size_t write_at(std::size_t off, std::span<const std::byte> d) noexcept;
  void grow(std::size_t n) noexcept { size_ += n; } // makes write_at bytes part of the ring
  void consume(std::size_t n) noexcept;
  void clear() noexcept { head_ = size_ = 0; }

private:
  [[nodiscard]] std::size_t wrap(std::size_t i) const noexcept;
  std::span<std::byte> buf_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
};

// The send buffer: bytes written by copy go to a ring; bytes the caller lends (an external
// span, named by a token) are sent from where they are. Both are kept in write order as a
// queue of ranges. When acknowledged data finishes an external range, its token is
// released (`take_released`) and the caller may reuse the memory.
class send_buffer {
public:
  static constexpr unsigned max_ranges = 8;

  send_buffer() noexcept = default;
  explicit send_buffer(std::span<std::byte> ring) noexcept : ring_(ring) {}
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  // The bytes of the newest range not yet acknowledged (0 when the buffer is empty).
  [[nodiscard]] std::size_t back_size() const noexcept {
    return count_ == 0 ? 0 : ranges_[last()].len;
  }
  [[nodiscard]] std::size_t ring_free() const noexcept {
    return count_ == max_ranges && !ranges_[last()].ring ? 0 : ring_.free();
  }
  [[nodiscard]] std::size_t ring_capacity() const noexcept { return ring_.capacity(); }
  // A free range, and room in the released list for its token (tokens wait there until
  // the caller takes them).
  [[nodiscard]] bool external_room() const noexcept {
    return count_ < max_ranges && count_ + released_count_ < max_ranges;
  }
  std::size_t push(std::span<const std::byte> d) noexcept;
  bool push_external(std::span<const std::byte> d, std::uint16_t token) noexcept;
  std::size_t peek(std::size_t off, std::span<std::byte> out) const noexcept;
  void consume(std::size_t n) noexcept;
  // Every external range goes to the released list, as if acknowledged.
  void clear() noexcept;
  std::optional<std::uint16_t> take_released() noexcept {
    if (released_count_ == 0)
      return std::nullopt;
    return released_[--released_count_];
  }

private:
  struct range {
    const std::byte* data; // external bytes not yet consumed; unused for ring ranges
    std::uint32_t len;
    std::uint16_t token;
    bool ring;
  };
  unsigned last() const noexcept { return (head_ + count_ - 1) % max_ranges; }
  void release(std::uint16_t t) noexcept { released_[released_count_++] = t; }
  byte_ring ring_;
  range ranges_[max_ranges]{};
  unsigned head_ = 0, count_ = 0;
  std::size_t size_ = 0;
  std::uint16_t released_[max_ranges]{};
  unsigned released_count_ = 0;
};

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
