// Exclusive owned buffer (decision 0012).
//
// A lease is the unique owner of a block of storage of `capacity` bytes. Within it, the
// active region [offset, offset + size) holds data; the bytes before it are headroom (for
// prepending protocol headers) and the bytes after it are spare (for appending). Destroying
// a non-empty lease returns the storage to whoever supplied it through its release
// function. A lease with a null release function borrows static storage.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>

namespace vtr {

using release_fn = void (*)(void* ctx, std::byte* storage) noexcept;

class lease {
public:
  // The storage and who wants it back, out of the lease's hands: detach().
  struct raw {
    std::byte* storage;
    std::uint32_t capacity;
    release_fn release;
    void* ctx;
  };

  lease() noexcept = default;
  lease(std::byte* storage, std::uint32_t capacity, release_fn release, void* ctx) noexcept
      : data_(storage), release_(release), ctx_(ctx), capacity_(capacity) {}

  // Borrows caller-owned storage; nothing happens on destruction. Capacities are 32-bit:
  // a span of 4 GiB or more panics rather than being cut to its low 32 bits. The active region
  // is empty, whatever the memory holds: commit(n) after filling it, for n bytes in use.
  static lease borrow(std::span<std::byte> s) noexcept {
    VTR_ASSERT(s.size() <= UINT32_MAX);
    return lease(s.data(), static_cast<std::uint32_t>(s.size()), nullptr, nullptr);
  }

  // Lends memory that `owner` wants back: `owner.give_back()`, which must be noexcept, is
  // called once, when the lease ends: on the thread that ends it, or that drops the last slice
  // of it once it was shared. It may lend the memory again, or delete `owner`. `owner` stays
  // where it is and outlives the lease. Who needs to be told which memory it was takes the
  // constructor. The active region starts empty, as with borrow(). A span of no memory (its
  // data() is null), and 4 GiB or more, panics.
  template <class Owner>
    requires(!std::is_const_v<Owner>) && requires(Owner& whose) {
      { whose.give_back() } noexcept;
    }
  [[nodiscard]] static lease lend(std::span<std::byte> storage, Owner& owner) noexcept {
    VTR_ASSERT(storage.data() != nullptr && storage.size() <= UINT32_MAX);
    return lease(
        storage.data(), static_cast<std::uint32_t>(storage.size()),
        [](void* whose, std::byte*) noexcept { static_cast<Owner*>(whose)->give_back(); },
        __builtin_addressof(owner));
  }

  lease(lease&& o) noexcept
      : data_(std::exchange(o.data_, nullptr)), release_(std::exchange(o.release_, nullptr)),
        ctx_(std::exchange(o.ctx_, nullptr)), capacity_(std::exchange(o.capacity_, 0)),
        offset_(std::exchange(o.offset_, 0)), size_(std::exchange(o.size_, 0)) {}
  // What it held goes back last, when this lease has the new storage already.
  lease& operator=(lease&& o) noexcept {
    if (this != &o) {
      const raw old{data_, capacity_, release_, ctx_};
      data_ = std::exchange(o.data_, nullptr);
      release_ = std::exchange(o.release_, nullptr);
      ctx_ = std::exchange(o.ctx_, nullptr);
      capacity_ = std::exchange(o.capacity_, 0);
      offset_ = std::exchange(o.offset_, 0);
      size_ = std::exchange(o.size_, 0);
      give_back(old);
    }
    return *this;
  }
  lease(const lease&) = delete;
  lease& operator=(const lease&) = delete;
  ~lease() { give_back({data_, capacity_, release_, ctx_}); }

  // Returns the storage now. The lease is empty before the release function runs, so that one
  // may fill it again.
  void reset() noexcept { give_back(detach()); }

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

  // Every count of bytes below is a std::size_t: one of 4 GiB or more is too large and panics,
  // where a narrower parameter would take its low 32 bits.

  // Empties the active region and places it `headroom` bytes into the storage.
  void clear(std::size_t headroom = 0) noexcept {
    VTR_ASSERT(headroom <= capacity_);
    offset_ = static_cast<std::uint32_t>(headroom);
    size_ = 0;
  }
  // Marks n spare bytes (already written) as part of the active region.
  void commit(std::size_t n) noexcept {
    VTR_ASSERT(n <= tailroom());
    size_ += static_cast<std::uint32_t>(n);
  }
  // Grows the active region at the front by n headroom bytes and returns them, for the caller
  // to write: they hold what was there. For one character pass a string_view of it.
  std::span<std::byte> prepend(std::size_t n) noexcept {
    VTR_ASSERT(n <= offset_);
    offset_ -= static_cast<std::uint32_t>(n);
    size_ += static_cast<std::uint32_t>(n);
    return {data_ + offset_, n};
  }
  // Copies `text` in front of the active region and returns where it went. It must fit
  // (asserted): clear(headroom) leaves the room, and headroom() says how much there is.
  std::span<std::byte> prepend(std::string_view text) noexcept {
    return prepend(std::as_bytes(std::span<const char>(text.data(), text.size())));
  }
  // The same for a literal, as with append().
  template <std::size_t N>
  std::span<std::byte> prepend(const char (&literal)[N]) noexcept {
    VTR_ASSERT(literal[N - 1] == '\0');
    return prepend(std::string_view(literal, N - 1));
  }
  template <std::size_t N>
  std::span<std::byte> prepend(char (&)[N]) = delete;
  template <class NotACount>
    requires std::same_as<NotACount, char> || std::same_as<NotACount, bool>
  std::span<std::byte> prepend(NotACount) = delete;
  // The same for bytes, which are not in this lease's own headroom.
  std::span<std::byte> prepend(std::span<const std::byte> bytes) noexcept {
    const auto front = prepend(bytes.size());
    if (!bytes.empty())
      std::memcpy(front.data(), bytes.data(), bytes.size());
    return front;
  }
  // Grows the active region at the back by n spare bytes and returns them, for the caller to
  // write: they hold what was there. For one character pass a string_view of it.
  std::span<std::byte> append(std::size_t n) noexcept {
    VTR_ASSERT(n <= tailroom());
    auto s = std::span<std::byte>(data_ + offset_ + size_, n);
    size_ += static_cast<std::uint32_t>(n);
    return s;
  }
  // Copies `text` to the back of the active region and returns where it went. It must fit
  // (asserted, as for append(n)): ask tailroom() first where a stranger chose its length.
  std::span<std::byte> append(std::string_view text) noexcept {
    return append(std::as_bytes(std::span<const char>(text.data(), text.size())));
  }
  // The same for a literal, or another array of const char that ends with a 0 (asserted): all
  // of it but that 0. An array that is written to does not say how much of it is text: pass a
  // string_view of that much.
  template <std::size_t N>
  std::span<std::byte> append(const char (&literal)[N]) noexcept {
    VTR_ASSERT(literal[N - 1] == '\0');
    return append(std::string_view(literal, N - 1));
  }
  template <std::size_t N>
  std::span<std::byte> append(char (&)[N]) = delete;
  template <class NotACount>
    requires std::same_as<NotACount, char> || std::same_as<NotACount, bool>
  std::span<std::byte> append(NotACount) = delete;
  // The same for bytes, which are not in this lease's own spare.
  std::span<std::byte> append(std::span<const std::byte> bytes) noexcept {
    const auto room = append(bytes.size());
    if (!bytes.empty())
      std::memcpy(room.data(), bytes.data(), bytes.size());
    return room;
  }
  void trim_front(std::size_t n) noexcept {
    VTR_ASSERT(n <= size_);
    offset_ += static_cast<std::uint32_t>(n);
    size_ -= static_cast<std::uint32_t>(n);
  }
  void trim_back(std::size_t n) noexcept {
    VTR_ASSERT(n <= size_);
    size_ -= static_cast<std::uint32_t>(n);
  }
  void set_region(std::uint32_t offset, std::uint32_t size) noexcept {
    VTR_ASSERT(offset <= capacity_ && size <= capacity_ - offset);
    offset_ = offset;
    size_ = size;
  }

  // Gives up ownership without releasing; the caller becomes responsible for `release`. Where
  // the active region was is not in the answer: ask offset() and size() first.
  raw detach() noexcept {
    raw r{data_, capacity_, release_, ctx_};
    data_ = nullptr;
    release_ = nullptr;
    ctx_ = nullptr;
    capacity_ = offset_ = size_ = 0;
    return r;
  }

private:
  static void give_back(const raw& old) noexcept {
    if (old.storage && old.release)
      old.release(old.ctx, old.storage);
  }

  std::byte* data_ = nullptr;
  release_fn release_ = nullptr;
  void* ctx_ = nullptr;
  std::uint32_t capacity_ = 0;
  std::uint32_t offset_ = 0;
  std::uint32_t size_ = 0;
};

// Fixed inline storage usable as a borrowed lease. It outlives its leases, and is neither
// copied nor moved: a lease in the copy would point into the original.
template <std::size_t N, std::size_t Align = alignof(std::max_align_t)>
struct static_storage {
  alignas(Align) std::byte bytes[N];
  static_storage() = default;
  static_storage(const static_storage&) = delete;
  static_storage& operator=(const static_storage&) = delete;
  lease borrow() noexcept { return lease::borrow(std::span<std::byte>(bytes)); }
};

} // namespace vtr
