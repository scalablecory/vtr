// The bus's slots: those the caller provides, then pages of more from its source, one at a
// time. A slot never moves. The pages go back with the table, not before: a load that needed
// them once may again.
#pragma once

#include <cstddef>
#include <iterator>
#include <new>
#include <span>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/growing_op_table.hpp>

namespace vtr::hyperv::detail {

// A forward range of `Slot`. Constness is shallow, as a span's.
template <class Slot>
class slot_table {
  struct chunk {
    chunk* next = nullptr;
  };
  static constexpr std::size_t first_offset =
      (sizeof(chunk) + alignof(Slot) - 1) / alignof(Slot) * alignof(Slot);

public:
  static constexpr std::size_t per_page = (shared_page_bytes - first_offset) / sizeof(Slot);
  static_assert(per_page >= 1 && alignof(Slot) <= shared_page_bytes);

  class iterator {
  public:
    using value_type = Slot;
    using difference_type = std::ptrdiff_t;
    iterator() = default;
    Slot& operator*() const noexcept { return *at_; }
    Slot* operator->() const noexcept { return at_; }
    iterator& operator++() noexcept {
      if (++at_ == end_)
        *this = in(next_);
      return *this;
    }
    iterator operator++(int) noexcept {
      const iterator before = *this;
      ++*this;
      return before;
    }
    bool operator==(const iterator& other) const noexcept { return at_ == other.at_; }

  private:
    friend class slot_table;
    iterator(Slot* at, std::size_t count, chunk* next) noexcept
        : at_(at), end_(at + count), next_(next) {}
    static iterator in(chunk* which) noexcept {
      return which == nullptr ? iterator() : iterator(slots_of(which), per_page, which->next);
    }
    Slot* at_ = nullptr;
    Slot* end_ = nullptr;
    chunk* next_ = nullptr;
  };

  // Both outlive the object. A source with no `take` gives nothing.
  slot_table(std::span<Slot> first, io::op_page_source source) noexcept
      : first_(first), source_(source) {}
  slot_table(const slot_table&) = delete;
  slot_table& operator=(const slot_table&) = delete;
  ~slot_table() {
    while (chunk* const which = chunks_) {
      chunks_ = which->next;
      for (std::size_t i = 0; i < per_page; ++i)
        slots_of(which)[i].~Slot();
      source_.give(source_.ctx, which, shared_page_bytes);
    }
  }

  [[nodiscard]] iterator begin() const noexcept {
    return first_.empty() ? iterator::in(chunks_) : iterator(first_.data(), first_.size(), chunks_);
  }
  [[nodiscard]] iterator end() const noexcept { return {}; }

  // One page of new slots: the first of them, or null when the source has none.
  Slot* grow() noexcept {
    void* const page =
        source_.take == nullptr ? nullptr : source_.take(source_.ctx, shared_page_bytes);
    if (page == nullptr)
      return nullptr;
    chunks_ = ::new (page) chunk{chunks_};
    Slot* const first = slots_of(chunks_);
    make(first, first + per_page);
    return first;
  }

private:
  // Out of line, where Clang does not know the count: it writes out each of a page's slots
  // otherwise, in some 2 KB of code that runs once.
  [[gnu::noinline]] static void make(Slot* at, const Slot* end) noexcept {
    for (; at != end; ++at)
      ::new (static_cast<void*>(at)) Slot{};
  }

  static Slot* slots_of(chunk* which) noexcept {
    return reinterpret_cast<Slot*>(reinterpret_cast<std::byte*>(which) + first_offset);
  }

  std::span<Slot> first_;
  chunk* chunks_ = nullptr; // the newest first
  io::op_page_source source_;
};

} // namespace vtr::hyperv::detail
