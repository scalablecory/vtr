// Exclusive owned buffer (decision 0012).
//
// A lease is the unique owner of a block of storage of `capacity` bytes. Within it, the
// active region [offset, offset + size) holds data; the bytes before it are headroom (for
// prepending protocol headers) and the bytes after it are spare (for appending). Destroying
// a non-empty lease returns the storage to whoever supplied it through its release
// function. A lease with a null release function borrows static storage.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>

namespace vtr {

using release_fn = void (*)(void* ctx, std::byte* storage) noexcept;

class lease {
public:
  lease() noexcept = default;
  lease(std::byte* storage, std::uint32_t capacity, release_fn release, void* ctx) noexcept
      : data_(storage), release_(release), ctx_(ctx), capacity_(capacity) {}

  // Borrows caller-owned storage; nothing happens on destruction. Capacities are 32-bit:
  // a span of 4 GiB or more panics rather than being cut to its low 32 bits.
  static lease borrow(std::span<std::byte> s) noexcept {
    VTR_ASSERT(s.size() <= UINT32_MAX);
    return lease(s.data(), static_cast<std::uint32_t>(s.size()), nullptr, nullptr);
  }

  lease(lease&& o) noexcept
      : data_(std::exchange(o.data_, nullptr)), release_(std::exchange(o.release_, nullptr)),
        ctx_(std::exchange(o.ctx_, nullptr)), capacity_(std::exchange(o.capacity_, 0)),
        offset_(std::exchange(o.offset_, 0)), size_(std::exchange(o.size_, 0)) {}
  lease& operator=(lease&& o) noexcept {
    if (this != &o) {
      reset();
      data_ = std::exchange(o.data_, nullptr);
      release_ = std::exchange(o.release_, nullptr);
      ctx_ = std::exchange(o.ctx_, nullptr);
      capacity_ = std::exchange(o.capacity_, 0);
      offset_ = std::exchange(o.offset_, 0);
      size_ = std::exchange(o.size_, 0);
    }
    return *this;
  }
  lease(const lease&) = delete;
  lease& operator=(const lease&) = delete;
  ~lease() { reset(); }

  // Returns the storage now.
  void reset() noexcept {
    if (data_ && release_)
      release_(ctx_, data_);
    data_ = nullptr;
    release_ = nullptr;
    ctx_ = nullptr;
    capacity_ = offset_ = size_ = 0;
  }

  [[nodiscard]] bool empty() const noexcept { return data_ == nullptr; }
  explicit operator bool() const noexcept { return data_ != nullptr; }

  [[nodiscard]] std::uint32_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] std::uint32_t offset() const noexcept { return offset_; }
  [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
  [[nodiscard]] std::uint32_t headroom() const noexcept { return offset_; }
  [[nodiscard]] std::uint32_t tailroom() const noexcept { return capacity_ - offset_ - size_; }

  [[nodiscard]] std::byte* storage() const noexcept { return data_; }
  [[nodiscard]] std::span<std::byte> bytes() const noexcept { return {data_ + offset_, size_}; }
  [[nodiscard]] std::span<std::byte> spare() const noexcept {
    return {data_ + offset_ + size_, tailroom()};
  }

  // Empties the active region and places it `headroom` bytes into the storage.
  void clear(std::uint32_t headroom = 0) noexcept {
    VTR_ASSERT(headroom <= capacity_);
    offset_ = headroom;
    size_ = 0;
  }
  // Marks n spare bytes (already written) as part of the active region.
  void commit(std::uint32_t n) noexcept {
    VTR_ASSERT(n <= tailroom());
    size_ += n;
  }
  // Grows the active region at the front by n headroom bytes and returns them.
  std::span<std::byte> prepend(std::uint32_t n) noexcept {
    VTR_ASSERT(n <= offset_);
    offset_ -= n;
    size_ += n;
    return {data_ + offset_, n};
  }
  // Grows the active region at the back by n spare bytes and returns them.
  std::span<std::byte> append(std::uint32_t n) noexcept {
    VTR_ASSERT(n <= tailroom());
    auto s = std::span<std::byte>(data_ + offset_ + size_, n);
    size_ += n;
    return s;
  }
  // Copies `text` to the back of the active region and returns where it went. It must fit
  // (asserted, as for append(n)): ask tailroom() first where a stranger chose its length.
  std::span<std::byte> append(std::string_view text) noexcept {
    return append(std::as_bytes(std::span<const char>(text.data(), text.size())));
  }
  // The same for a literal: all of it but the 0 that ends it (asserted). An array that is
  // written to does not say how much of it is text: pass a string_view of that much.
  template <std::size_t N>
  std::span<std::byte> append(const char (&literal)[N]) noexcept {
    VTR_ASSERT(literal[N - 1] == '\0');
    return append(std::string_view(literal, N - 1));
  }
  template <std::size_t N>
  std::span<std::byte> append(char (&)[N]) = delete;
  // The same for bytes, which are not in this lease's own spare.
  std::span<std::byte> append(std::span<const std::byte> bytes) noexcept {
    VTR_ASSERT(bytes.size() <= tailroom());
    const auto room = append(static_cast<std::uint32_t>(bytes.size()));
    if (!bytes.empty())
      std::memcpy(room.data(), bytes.data(), bytes.size());
    return room;
  }
  void trim_front(std::uint32_t n) noexcept {
    VTR_ASSERT(n <= size_);
    offset_ += n;
    size_ -= n;
  }
  void trim_back(std::uint32_t n) noexcept {
    VTR_ASSERT(n <= size_);
    size_ -= n;
  }
  void set_region(std::uint32_t offset, std::uint32_t size) noexcept {
    VTR_ASSERT(offset <= capacity_ && size <= capacity_ - offset);
    offset_ = offset;
    size_ = size;
  }

  // Gives up ownership without releasing; the caller becomes responsible for `release`.
  struct raw {
    std::byte* storage;
    std::uint32_t capacity;
    release_fn release;
    void* ctx;
  };
  raw detach() noexcept {
    raw r{data_, capacity_, release_, ctx_};
    data_ = nullptr;
    release_ = nullptr;
    ctx_ = nullptr;
    capacity_ = offset_ = size_ = 0;
    return r;
  }

private:
  std::byte* data_ = nullptr;
  release_fn release_ = nullptr;
  void* ctx_ = nullptr;
  std::uint32_t capacity_ = 0;
  std::uint32_t offset_ = 0;
  std::uint32_t size_ = 0;
};

// Fixed inline storage usable as a borrowed lease.
template <std::size_t N, std::size_t Align = alignof(std::max_align_t)>
struct static_storage {
  alignas(Align) std::byte bytes[N];
  lease borrow() noexcept { return lease::borrow(std::span<std::byte>(bytes)); }
};

} // namespace vtr
