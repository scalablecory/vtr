// Bounded sequence of slices viewed as one logical byte string, with a cursor for parsing
// across segment boundaries, and a bounded scatter/gather vector (decision 0012).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/shared.hpp>

namespace vtr {

// Up to N pieces, none of them empty: `segment(0)` has bytes whenever `size()` is not 0. A
// chain that was moved from is empty. Copyable when its slices are.
template <class Slice, std::size_t N>
class chain {
public:
  chain() noexcept = default;
  chain(const chain&) = default;
  chain& operator=(const chain&) = default;
  chain(chain&& other) noexcept
      : segs_(std::move(other.segs_)), count_(std::exchange(other.count_, 0)),
        bytes_(std::exchange(other.bytes_, 0)) {}
  // Each line leaves a chain moved onto itself as it was: so do the slices' own moves.
  chain& operator=(chain&& other) noexcept {
    segs_ = std::move(other.segs_);
    count_ = std::exchange(other.count_, 0);
    bytes_ = std::exchange(other.bytes_, 0);
    return *this;
  }
  ~chain() = default;

  [[nodiscard]] std::size_t segments() const noexcept { return count_; }
  [[nodiscard]] std::size_t size() const noexcept { return bytes_; }
  [[nodiscard]] bool full() const noexcept { return count_ == N; }
  [[nodiscard]] const Slice& segment(std::size_t i) const noexcept { return segs_[i]; }

  // False when the chain is full; `s` is then released. A piece of no bytes needs no place:
  // it is released and the answer is true, full or not.
  [[nodiscard]] bool push_back(Slice s) noexcept {
    if (s.size() == 0)
      return true;
    if (count_ == N)
      return false;
    bytes_ += s.size();
    segs_[count_++] = std::move(s);
    return true;
  }

  // Drops n bytes from the front, releasing segments that become empty.
  void consume(std::size_t n) noexcept {
    VTR_ASSERT(n <= bytes_);
    bytes_ -= n;
    std::size_t drop = 0;
    while (n) {
      Slice& s = segs_[drop];
      if (n >= s.size()) {
        n -= s.size();
        s.reset();
        ++drop;
      } else {
        s.trim_front(static_cast<std::uint32_t>(n));
        n = 0;
      }
    }
    for (std::size_t i = drop; i < count_; ++i)
      segs_[i - drop] = std::move(segs_[i]);
    count_ -= drop;
  }

  // Copies up to out.size() bytes starting at logical offset `from`; returns bytes copied.
  std::size_t copy_out(std::size_t from, std::span<std::byte> out) const noexcept {
    std::size_t done = 0;
    for (std::size_t i = 0; i < count_ && done < out.size(); ++i) {
      auto b = segs_[i].bytes();
      if (from >= b.size()) {
        from -= b.size();
        continue;
      }
      std::size_t n = std::min(b.size() - from, out.size() - done);
      std::memcpy(out.data() + done, b.data() + from, n);
      done += n;
      from = 0;
    }
    return done;
  }

  // Logical offset of the first occurrence of `needle` at or after `from`.
  [[nodiscard]] std::optional<std::size_t> find(std::byte needle,
                                                std::size_t from = 0) const noexcept {
    std::size_t base = 0;
    for (std::size_t i = 0; i < count_; ++i) {
      auto b = segs_[i].bytes();
      if (from < base + b.size()) {
        std::size_t start = from > base ? from - base : 0;
        if (auto* p = static_cast<const std::byte*>(
                std::memchr(b.data() + start, std::to_integer<int>(needle), b.size() - start)))
          return base + static_cast<std::size_t>(p - b.data());
      }
      base += b.size();
    }
    return std::nullopt;
  }

  // Byte at a logical offset (bounds-checked).
  [[nodiscard]] std::byte at(std::size_t off) const noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
      auto b = segs_[i].bytes();
      if (off < b.size())
        return b[off];
      off -= b.size();
    }
    vtr::panic("chain::at out of range");
  }

private:
  std::array<Slice, N> segs_{};
  std::size_t count_ = 0;
  std::size_t bytes_ = 0;
};

// Bounded scatter/gather list of borrowed spans for vectored submission.
template <std::size_t N>
class io_vector {
public:
  [[nodiscard]] bool push_back(std::span<const std::byte> s) noexcept {
    if (count_ == N)
      return false;
    v_[count_++] = s;
    total_ += s.size();
    return true;
  }
  [[nodiscard]] std::size_t count() const noexcept { return count_; }
  [[nodiscard]] std::size_t total() const noexcept { return total_; }
  [[nodiscard]] std::span<const std::span<const std::byte>> spans() const noexcept {
    return {v_.data(), count_};
  }
  static constexpr std::size_t capacity = N;

private:
  std::array<std::span<const std::byte>, N> v_{};
  std::size_t count_ = 0;
  std::size_t total_ = 0;
};

} // namespace vtr
