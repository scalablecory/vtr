// A list that grows in an arena (decision 0251 item 4): its elements lie side by side, in the
// order in which they were added.
//
// Growth: in place while the list is the arena's newest piece and the page has the room, else
// into a new piece of twice the size. The old pieces stay taken until the arena gives them
// back, so a list that had to move each time holds up to four times the bytes of its
// elements; reserve() avoids that where the number is known. In an arena that has a room and
// nothing else, that doubling can want more than the room has left, which ends the program
// (arena.hpp): reserve there.
//
// The arena must outlive the list, and so must the piece the list is in: after a release, or
// a rewind to a position taken before the list last grew, it may only be destroyed or
// assigned to. clear() is no cure, as it keeps the piece: assign a new list. After another
// arena's adopt() took the piece, the list still grows from the arena it was made with, so it
// must not outlive that one either. Elements move when the list grows: a pointer to one is
// good until then. No destructor runs, so T needs none, and a move is a copy of bytes.
#pragma once

#include <cstddef>
#include <cstdint>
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

  // Adds `value`, which may be an element of this list.
  void push_back(const T& value) noexcept {
    if (size_ == capacity_) [[unlikely]]
      grow(1); // the piece it moves from is still there to be read
    ::new (static_cast<void*>(first_ + size_)) T(value);
    ++size_;
  }
  // Adds all of `values`. They may be in this list, or have been before it was cut.
  void append(std::span<const T> values) noexcept {
    if (values.size() > capacity_ - size_)
      grow(values.size());
    if (!values.empty()) // the piece it moved from is still there to be read
      std::memmove(static_cast<void*>(first_ + size_), values.data(), values.size_bytes());
    size_ += values.size();
  }
  // Adds text to a list of characters: anything that is a string_view, as a std::string is.
  template <class Text>
    requires(std::is_same_v<T, char> && !std::is_array_v<Text> &&
             std::is_convertible_v<const Text&, std::string_view>)
  void append(const Text& text) noexcept {
    const std::string_view added = text;
    append(std::span<const char>(added.data(), added.size()));
  }
  // Adds a literal: all of it but the 0 that ends it (asserted). An array that is written to
  // does not say how much of it is text: pass a string_view of that much.
  template <std::size_t N>
    requires std::is_same_v<T, char>
  void append(const char (&literal)[N]) noexcept {
    VTR_ASSERT(literal[N - 1] == '\0');
    append(std::span<const char>(literal, N - 1));
  }
  template <std::size_t N>
    requires std::is_same_v<T, char>
  void append(char (&)[N]) = delete;
  // Room for `count` elements in all, so that the list does not move before it has more.
  // A list that has no piece yet takes one of just that size, or of 64 bytes.
  void reserve(std::size_t count) noexcept {
    if (count > capacity_)
      grow(count - size_);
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
  // Room for `more` elements after the last, and for as many again as there are: in this
  // piece, longer, or in a new one. Out of line: a push that has room is a copy and a count.
  [[gnu::noinline]] void grow(std::size_t more) noexcept {
    const std::size_t aim = capacity_ == 0 ? first_count : capacity_;
    const std::size_t extra = aim > more ? aim : more;
    // Past what a size can say: the most there is, which no arena gives.
    const std::size_t count = extra > SIZE_MAX - size_ ? SIZE_MAX : size_ + extra;
    const std::size_t bytes = array_bytes<T>(count);
    if (first_ == nullptr || !arena_->extend(first_, capacity_ * sizeof(T), bytes)) {
      void* const piece = arena_->allocate(bytes, alignof(T));
      if (size_ != 0)
        std::memcpy(piece, first_, size_ * sizeof(T));
      first_ = static_cast<T*>(piece);
    }
    capacity_ = count;
  }

  // Elements the first piece has room for: 64 bytes, and no fewer than four.
  static constexpr std::size_t first_count = sizeof(T) <= 16 ? 64 / sizeof(T) : 4;

  arena* arena_;             // where its pieces come from
  T* first_ = nullptr;       // the elements; null until there was one
  std::size_t size_ = 0;     // elements in the list
  std::size_t capacity_ = 0; // elements the piece at first_ has room for
};

} // namespace vtr::alloc
