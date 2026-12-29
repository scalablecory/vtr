// The memory of a connection, all from default_pool: what it reads into, which it shares with the
// values that look into it; what it sends; and the list of what the server owes.
//
// block, receive_buffer and out_bytes are mirrored in postgres' detail/block.hpp and
// detail/line.hpp, where an answer can span several blocks: change both.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <utility>
#include <vtr/allocators/pool.hpp>

namespace vtr::memcached::detail {

// The head of a piece of memory; the bytes lie behind it. The last one to let go gives it back,
// so a value stays good when its connection, or its cache, is gone.
struct block {
  // Of a usual one with its head: the largest that comes from a bucket of the pool without a
  // remainder.
  static constexpr std::size_t usual = 16384;

  std::size_t room;        // bytes behind the head
  std::uint32_t users = 1; // the connection, and values

  explicit block(std::size_t bytes) noexcept : room(bytes) {}
  [[nodiscard]] std::byte* bytes() noexcept { return reinterpret_cast<std::byte*>(this + 1); }

  // With room for `least` bytes; null without memory.
  static block* make(std::size_t least) noexcept {
    const std::size_t room = std::max(least, usual - sizeof(block));
    void* const at = alloc::default_pool::allocate(sizeof(block) + room);
    return at == nullptr ? nullptr : ::new (at) block(room);
  }
  block* share() noexcept {
    ++users;
    return this;
  }
  void let_go() noexcept {
    if (--users == 0)
      alloc::default_pool::deallocate(this, sizeof(block) + room);
  }
};

// Bytes in a block, and a share of it; or none, which is not the same as no bytes. A moved-from
// one has none.
class held_bytes {
public:
  held_bytes() noexcept = default;
  // `bytes` lie in `in`.
  held_bytes(block& in, std::span<const std::byte> bytes) noexcept
      : in_(in.share()), bytes_(bytes) {}
  held_bytes(held_bytes&& from) noexcept
      : in_(std::exchange(from.in_, nullptr)), bytes_(std::exchange(from.bytes_, {})) {}
  held_bytes& operator=(held_bytes&& from) noexcept {
    std::swap(in_, from.in_);
    std::swap(bytes_, from.bytes_);
    return *this;
  }
  ~held_bytes() {
    if (in_ != nullptr)
      in_->let_go();
  }
  [[nodiscard]] bool is_there() const noexcept { return in_ != nullptr; }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return bytes_; }

private:
  block* in_ = nullptr;
  std::span<const std::byte> bytes_;
};

// What a connection reads into. What is there and not taken lies in one piece.
class receive_buffer {
public:
  receive_buffer() noexcept = default;
  receive_buffer(const receive_buffer&) = delete;
  receive_buffer& operator=(const receive_buffer&) = delete;
  ~receive_buffer() {
    if (now_ != nullptr)
      now_->let_go();
  }

  // Room for the next read: a new block when this one is nearly full, or too small for `wants`
  // bytes, the size of what has begun. Empty without memory.
  std::span<std::byte> room(std::size_t wants) noexcept {
    if (now_ != nullptr && begin_ == end_ && now_->users == 1)
      begin_ = end_ = 0;
    if (now_ == nullptr || now_->room - end_ < least_read || now_->room - begin_ < wants) {
      block* const more = block::make(std::max(wants, end_ - begin_ + least_read));
      if (more == nullptr)
        return {};
      if (now_ != nullptr) {
        std::copy(now_->bytes() + begin_, now_->bytes() + end_, more->bytes());
        now_->let_go();
      }
      now_ = more;
      end_ -= begin_;
      begin_ = 0;
    }
    return {now_->bytes() + end_, now_->room - end_};
  }
  void came(std::size_t bytes) noexcept { end_ += bytes; }
  // What came and was not taken.
  [[nodiscard]] std::span<const std::byte> all() const noexcept {
    if (now_ == nullptr)
      return {};
    return {now_->bytes() + begin_, end_ - begin_};
  }
  void take(std::size_t bytes) noexcept { begin_ += bytes; }
  // Where all() lies.
  [[nodiscard]] block& current() noexcept { return *now_; }

private:
  static constexpr std::size_t least_read = 4096;

  block* now_ = nullptr;
  std::size_t begin_ = 0; // of what was not taken
  std::size_t end_ = 0;   // of what came
};

// Bytes in one piece that grows.
class out_bytes {
public:
  out_bytes() noexcept = default;
  out_bytes(const out_bytes&) = delete;
  out_bytes& operator=(const out_bytes&) = delete;
  ~out_bytes() { drop(); }

  // Room for `count` more behind what is there; empty without memory.
  std::span<std::byte> more(std::size_t count) noexcept {
    if (room_ - size_ < count) {
      const std::size_t room = std::max({size_ + count, room_ * 2, std::size_t{4096}});
      auto* const bytes = static_cast<std::byte*>(alloc::default_pool::allocate(room));
      if (bytes == nullptr)
        return {};
      std::copy_n(bytes_, size_, bytes);
      alloc::default_pool::deallocate(bytes_, room_);
      bytes_ = bytes;
      room_ = room;
    }
    return {bytes_ + size_, count};
  }
  void added(std::size_t count) noexcept { size_ += count; }
  [[nodiscard]] std::span<std::byte> all() const noexcept { return {bytes_, size_}; }
  // Forgets the bytes. The memory stays, but for that of an unusually large piece.
  void clear() noexcept {
    size_ = 0;
    if (room_ > kept)
      drop();
  }
  void swap(out_bytes& with) noexcept {
    std::swap(bytes_, with.bytes_);
    std::swap(size_, with.size_);
    std::swap(room_, with.room_);
  }

private:
  static constexpr std::size_t kept = 65536;
  void drop() noexcept {
    alloc::default_pool::deallocate(bytes_, room_);
    bytes_ = nullptr;
    size_ = room_ = 0;
  }

  std::byte* bytes_ = nullptr;
  std::size_t size_ = 0, room_ = 0;
};

// A queue in one piece that grows, for plain values. Its places are found by how far they are
// from the first.
template <class T>
class growing_ring {
public:
  growing_ring() noexcept = default;
  growing_ring(const growing_ring&) = delete;
  growing_ring& operator=(const growing_ring&) = delete;
  ~growing_ring() { alloc::default_pool::deallocate(places_, room_ * sizeof(T)); }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] T& operator[](std::size_t i) noexcept {
    return places_[(first_ + i) & (room_ - 1)];
  }
  void pop_front() noexcept {
    first_ = (first_ + 1) & (room_ - 1);
    --size_;
  }
  // False without memory: then nothing has changed.
  bool push_back(const T& value) noexcept {
    if (size_ == room_ && !grow())
      return false;
    ++size_;
    (*this)[size_ - 1] = value;
    return true;
  }

private:
  bool grow() noexcept {
    const std::size_t room = room_ == 0 ? 64 : room_ * 2; // a power of two: see operator[]
    void* const at = alloc::default_pool::allocate(room * sizeof(T));
    if (at == nullptr)
      return false;
    T* const places = static_cast<T*>(at);
    for (std::size_t i = 0; i < room; ++i)
      ::new (places + i) T(i < size_ ? (*this)[i] : T{});
    alloc::default_pool::deallocate(places_, room_ * sizeof(T));
    places_ = places;
    room_ = room;
    first_ = 0;
    return true;
  }

  T* places_ = nullptr;
  std::size_t room_ = 0, first_ = 0, size_ = 0;
};

} // namespace vtr::memcached::detail
