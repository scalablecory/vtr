// Internal to http3 (not part of its interface): a byte queue on the general heap
// (alloc::arena_memory's take and give), for output a QUIC stream cannot take yet and for
// a field section gathered across reads. Grows by doubling, without a ceiling of its own:
// a refused growth is a value the caller answers at once (decision 0124).
#pragma once

#include <cstddef>
#include <cstring>
#include <span>
#include <vtr/arena/arena.hpp>

namespace vtr::http3::detail {

// Bytes appended at the back and consumed from the front. Neither copied nor moved: it
// owns its block. The memory must outlive it.
class byte_queue {
public:
  explicit byte_queue(alloc::arena_memory& memory) noexcept : memory_(&memory) {}
  byte_queue(const byte_queue&) = delete;
  byte_queue& operator=(const byte_queue&) = delete;
  ~byte_queue() { release(); }

  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return {data_ + begin_, end_ - begin_};
  }
  [[nodiscard]] std::size_t size() const noexcept { return end_ - begin_; }
  [[nodiscard]] bool empty() const noexcept { return end_ == begin_; }

  // Room for `n` more octets at the back, written through the returned pointer and kept
  // with commit(n); nullptr when the heap refuses (nothing changed).
  std::byte* reserve(std::size_t n) noexcept {
    if (capacity_ - end_ >= n)
      return data_ + end_;
    const std::size_t live = end_ - begin_;
    if (begin_ != 0 && capacity_ - live >= n) {
      std::memmove(data_, data_ + begin_, live);
      begin_ = 0;
      end_ = live;
      return data_ + end_;
    }
    std::size_t want = capacity_ ? capacity_ * 2 : 256;
    while (want - live < n)
      want *= 2;
    auto* block = static_cast<std::byte*>(memory_->take(memory_->ctx, want, 16));
    if (block == nullptr)
      return nullptr;
    if (live != 0)
      std::memcpy(block, data_ + begin_, live);
    release();
    data_ = block;
    capacity_ = want;
    begin_ = 0;
    end_ = live;
    return data_ + end_;
  }
  void commit(std::size_t n) noexcept { end_ += n; }
  // Appends `bytes`; false when the heap refuses (nothing appended).
  bool append(std::span<const std::byte> bytes) noexcept {
    std::byte* to = reserve(bytes.size());
    if (to == nullptr)
      return false;
    if (!bytes.empty())
      std::memcpy(to, bytes.data(), bytes.size());
    commit(bytes.size());
    return true;
  }
  // Drops `n` octets from the front.
  void consume(std::size_t n) noexcept {
    begin_ += n;
    if (begin_ == end_)
      begin_ = end_ = 0;
  }
  // Gives the block back.
  void release() noexcept {
    if (data_ != nullptr)
      memory_->give(memory_->ctx, data_, capacity_, 16);
    data_ = nullptr;
    capacity_ = begin_ = end_ = 0;
  }

private:
  alloc::arena_memory* memory_;
  std::byte* data_ = nullptr;       // the block, from memory_->take
  std::size_t capacity_ = 0;        // its size
  std::size_t begin_ = 0, end_ = 0; // the live octets
};

} // namespace vtr::http3::detail
