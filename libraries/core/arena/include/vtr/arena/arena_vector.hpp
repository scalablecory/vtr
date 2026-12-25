// A list that grows in an arena (decision 0251 item 4): its elements lie side by side, in the
// order in which they were added.
//
// Growth: in place while the list is the arena's newest piece and the page has the room, else
// into a new piece of twice the size, or as near to that as there is memory for. The old
// piece stays taken until the arena gives it back, so a list that had to move holds up to
// twice its size; reserve() avoids that where the number is known.
//
// Exhaustion is a value: `false`, with the list as it was.
//
// The arena must outlive the list, and so must the piece the list is in: after a release, or
// a rewind to a position taken before the list last grew, it may only be destroyed or
// assigned to. Elements move when the list grows: a pointer to one is good until then. No
// destructor runs, so T needs none, and a move is a copy of bytes.
#pragma once

#include <cstddef>
#include <cstring>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::alloc {

// The list (this header's comment). Moved, not copied; what it was moved from is empty.
template <class T>
class arena_vector {
  static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>,
                "an arena runs no destructor: arena_vector<T> takes trivially copyable types");

public:
  using value_type = T;
  using iterator = T*;
  using const_iterator = const T*;

  // An empty list in `memory`, which must outlive it. Takes nothing until the first element.
  explicit arena_vector(arena& memory) noexcept : arena_(&memory) {}
  arena_vector(arena_vector&& other) noexcept
      : arena_(other.arena_), first_(std::exchange(other.first_, nullptr)),
        size_(std::exchange(other.size_, 0)), capacity_(std::exchange(other.capacity_, 0)) {}
  arena_vector& operator=(arena_vector&& other) noexcept {
    if (this != &other) {
      arena_ = other.arena_;
      first_ = std::exchange(other.first_, nullptr);
      size_ = std::exchange(other.size_, 0);
      capacity_ = std::exchange(other.capacity_, 0);
    }
    return *this;
  }
  ~arena_vector() = default;

  // Adds `value`, which may be an element of this list. false: no memory.
  [[nodiscard]] bool push_back(const T& value) noexcept {
    const T added = value;
    if (size_ == capacity_ && !grow(1)) [[unlikely]]
      return false;
    ::new (static_cast<void*>(first_ + size_)) T(added);
    ++size_;
    return true;
  }
  // Adds all of `values`, which may be in this list, or none. false: no memory.
  [[nodiscard]] bool append(std::span<const T> values) noexcept {
    if (values.size() > capacity_ - size_ && !grow(values.size()))
      return false;
    if (!values.empty()) // the piece it moved from is still there to be read
      std::memcpy(static_cast<void*>(first_ + size_), values.data(), values.size_bytes());
    size_ += values.size();
    return true;
  }
  // Adds text to a list of characters; of a literal, not the 0 that ends it.
  [[nodiscard]] bool append(std::string_view text) noexcept
    requires std::is_same_v<T, char>
  {
    return append(std::span<const char>(text.data(), text.size()));
  }
  template <std::size_t N> // a literal is as good a span as it is a string_view
  [[nodiscard]] bool append(const char (&text)[N]) noexcept
    requires std::is_same_v<T, char>
  {
    return append(std::string_view(text));
  }
  // Room for `count` elements in all, so that the list does not move before it has more.
  // false: no memory.
  [[nodiscard]] bool reserve(std::size_t count) noexcept {
    return count <= capacity_ || grow(count - size_);
  }

  // Drops the last element, of a list that is not empty (asserted).
  void pop_back() noexcept {
    VTR_ASSERT(size_ > 0);
    --size_;
  }
  // Drops the elements from number `count` on; their room stays the list's.
  void truncate(std::size_t count) noexcept { size_ = count < size_ ? count : size_; }
  void clear() noexcept { size_ = 0; }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] T* data() noexcept { return first_; }
  [[nodiscard]] const T* data() const noexcept { return first_; }
  [[nodiscard]] T* begin() noexcept { return first_; }
  [[nodiscard]] const T* begin() const noexcept { return first_; }
  [[nodiscard]] T* end() noexcept { return first_ + size_; }
  [[nodiscard]] const T* end() const noexcept { return first_ + size_; }
  // The element with this number, which the list has (asserted).
  [[nodiscard]] T& operator[](std::size_t at) noexcept {
    VTR_ASSERT(at < size_);
    return first_[at];
  }
  [[nodiscard]] const T& operator[](std::size_t at) const noexcept {
    VTR_ASSERT(at < size_);
    return first_[at];
  }
  // The first and the last element of a list that is not empty (asserted).
  [[nodiscard]] T& front() noexcept { return (*this)[0]; }
  [[nodiscard]] const T& front() const noexcept { return (*this)[0]; }
  [[nodiscard]] T& back() noexcept { return (*this)[size_ - 1]; }
  [[nodiscard]] const T& back() const noexcept { return (*this)[size_ - 1]; }

private:
  // Room for `more` elements after the last; false, with nothing changed, when the arena
  // refuses even that. Out of line: a push that has room is a copy and a count.
  [[gnu::noinline]] bool grow(std::size_t more) noexcept {
    constexpr std::size_t most = max_request / sizeof(T);
    if (more > most - size_)
      return false;
    const std::size_t aim = capacity_ == 0 ? first_count : capacity_;
    for (std::size_t extra = aim > more ? aim - more : 0;; extra /= 2) {
      const std::size_t wanted = size_ + more + extra;
      if (wanted <= most && place(wanted)) {
        capacity_ = wanted;
        return true;
      }
      if (extra == 0)
        return false;
    }
  }
  // The elements in a piece with room for `count`: this one, longer, or a new one.
  bool place(std::size_t count) noexcept {
    if (first_ != nullptr && arena_->extend(first_, capacity_ * sizeof(T), count * sizeof(T)))
      return true;
    void* const piece = arena_->allocate(count * sizeof(T), alignof(T));
    if (piece == nullptr)
      return false;
    if (size_ != 0)
      std::memcpy(piece, first_, size_ * sizeof(T));
    first_ = static_cast<T*>(piece);
    return true;
  }

  // Elements the first piece has room for: 64 bytes, and no fewer than four.
  static constexpr std::size_t first_count = sizeof(T) <= 16 ? 64 / sizeof(T) : 4;

  arena* arena_;             // where its pieces come from
  T* first_ = nullptr;       // the elements; null until there was one
  std::size_t size_ = 0;     // elements in the list
  std::size_t capacity_ = 0; // elements the piece at first_ has room for
};

} // namespace vtr::alloc
