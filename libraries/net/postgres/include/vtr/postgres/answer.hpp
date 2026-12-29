// What a statement gave, as the program's own type:
//
//   const auto found = co_await shop.one<product>("select id, name from ...", id); // row<product>
//   if (!found)
//     co_return web::not_found();
//   use(found->name);
//
//   for (const product& each : page)    // rows<product>
//     use(each.name);
//
// The texts and bytes in them are not copied: they look into what the server sent, which the
// answer holds. So they are good for as long as the answer is there, and no longer:
//
//   std::string_view name = found->name;       // good while `found` is
//   auto page = ... ; return page.front();     // its texts look into nothing: keep `page`,
//                                              // or return page.keep(arena)
//
// `keep(arena)` copies what looks into the answer and gives plain values that need it no more.
// An answer can be moved, and may outlive its database. It holds the block that its rows came
// in, 16 KiB or more, which it shares with its neighbors: keep(arena) is for what stays long.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/members/members.hpp>
#include <vtr/postgres/detail/block.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/row_type.hpp>

namespace vtr::postgres {

namespace detail {

template <class T>
using places_of = std::array<column_place, wanted_by<T>.size()>;

// The rows of an exchange as they came, in the order of the server. One that was moved from has
// none.
struct raw_rows {
  raw_rows() noexcept = default;
  raw_rows(raw_rows&& from) noexcept
      : blocks(std::move(from.blocks)), at(from.at), count(std::exchange(from.count, 0)) {}
  raw_rows& operator=(raw_rows&& from) noexcept {
    blocks = std::move(from.blocks);
    at = from.at;
    count = std::exchange(from.count, 0);
    return *this;
  }

  shared_blocks blocks;
  std::size_t at = 0;      // of the first row in the first block
  std::uint32_t count = 0; // of rows
};

// One value that needs its answer no more. Throws: out_of_space (no_memory).
template <class V>
V kept(alloc::arena& into, const V& value) {
  if constexpr (std::is_same_v<V, std::string_view>) {
    const auto copy = into.copy(value);
    if (!copy)
      raise_error(error::no_memory);
    return *copy;
  } else if constexpr (std::is_same_v<V, std::span<const std::byte>>) {
    const auto copy =
        into.copy(std::string_view(reinterpret_cast<const char*>(value.data()), value.size()));
    if (!copy)
      raise_error(error::no_memory);
    return std::as_bytes(std::span<const char>(copy->data(), copy->size()));
  } else {
    return value;
  }
}
template <class V>
std::optional<V> kept(alloc::arena& into, const std::optional<V>& value) {
  return value ? std::optional<V>(kept(into, *value)) : std::nullopt;
}
template <class T>
T kept_row(alloc::arena& into, const T& row) {
  if constexpr (is_plain_struct<T>)
    return std::apply([&](const auto&... member) { return T{kept(into, member)...}; },
                      members::tie_members<members::count_of<T>>(row));
  else
    return kept(into, row);
}

} // namespace detail

// A row, or none.
template <class T>
class row {
public:
  row() noexcept = default;
  // One that was moved from has none.
  row(row&& from) noexcept
      : blocks_(std::move(from.blocks_)), value_(std::exchange(from.value_, std::nullopt)) {}
  row& operator=(row&& from) noexcept {
    value_ = std::exchange(from.value_, std::nullopt);
    blocks_ = std::move(from.blocks_);
    return *this;
  }
  row(detail::raw_rows&& came, const detail::places_of<T>& places) noexcept
      : blocks_(std::move(came.blocks)) {
    if (came.count == 0)
      return;
    const auto message = std::span<const std::byte>(blocks_.first()->bytes() + came.at,
                                                    blocks_.first()->room - came.at);
    const auto head = read_head(message);
    value_.emplace(detail::row_as<T>(
        message.subspan(message_head::bytes, head->size - message_head::bytes), places));
  }

  [[nodiscard]] explicit operator bool() const noexcept { return value_.has_value(); }
  [[nodiscard]] bool has_value() const noexcept { return value_.has_value(); }
  // Of a row that is there; without one the program ends with a line that says so.
  const T& operator*() const& noexcept { return there(); }
  const T* operator->() const& noexcept { return &there(); }
  // Not of an answer that is gone after the line.
  const T& operator*() const&& = delete;
  const T* operator->() const&& = delete;

  // The row with its texts and bytes copied into the arena. Throws: out_of_space (no_memory).
  [[nodiscard]] T keep(alloc::arena& into) const { return detail::kept_row(into, there()); }

private:
  const T& there() const noexcept {
    if (!value_)
      panic("postgres: the statement gave no row, and its answer was not asked whether it did");
    return *value_;
  }

  detail::shared_blocks blocks_; // what the value looks into
  std::optional<T> value_;
};

// All rows, in the server's order. Each is put together when the loop comes to it, so many rows
// take no memory beside what came; a loop that needs them twice does it twice.
template <class T>
class rows {
public:
  using value_type = T;

  rows() noexcept = default;
  rows(detail::raw_rows&& came, const detail::places_of<T>& places) noexcept
      : came_(std::move(came)), places_(places) {}

  [[nodiscard]] std::size_t size() const noexcept { return came_.count; }
  [[nodiscard]] bool empty() const noexcept { return came_.count == 0; }

  // Goes through them once, or again from begin(). It gives a T, not a reference to one.
  class iterator {
  public:
    using value_type = T;
    using difference_type = std::ptrdiff_t;
    using iterator_concept = std::forward_iterator_tag;

    iterator() noexcept = default;
    T operator*() const noexcept {
      const auto head = read_head(bytes());
      return detail::row_as<T>(
          bytes().subspan(message_head::bytes, head->size - message_head::bytes), of_->places_);
    }
    iterator& operator++() noexcept {
      at_ += read_head(bytes())->size;
      --left_;
      find();
      return *this;
    }
    iterator operator++(int) noexcept {
      iterator old = *this;
      ++*this;
      return old;
    }
    friend bool operator==(const iterator& a, const iterator& b) noexcept {
      return a.left_ == b.left_;
    }

  private:
    friend class rows;
    explicit iterator(const rows& of) noexcept
        : of_(&of), block_(of.came_.blocks.first()), at_(of.came_.at), left_(of.came_.count) {}
    [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
      return {block_->bytes() + at_, block_->room - at_};
    }
    // The next row, from where we are: a notice can stand between two, and the next block begin.
    void find() noexcept {
      while (left_ != 0) {
        if (block_ != of_->came_.blocks.last() && at_ == block_->end) {
          block_ = block_->next;
          at_ = 0;
          continue;
        }
        const auto head = read_head(bytes());
        if (head->kind == 'D')
          return;
        at_ += head->size;
      }
    }

    const rows* of_ = nullptr;
    detail::block* block_ = nullptr;
    std::size_t at_ = 0;
    std::size_t left_ = 0;
  };
  // Not of an answer that is gone after the line: what a loop gives looks into it.
  [[nodiscard]] iterator begin() const& noexcept { return iterator(*this); }
  [[nodiscard]] iterator end() const& noexcept { return {}; }
  iterator begin() const&& = delete;
  iterator end() const&& = delete;

  // The first; without one the program ends with a line that says so.
  [[nodiscard]] T front() const& noexcept {
    if (empty())
      panic("postgres: the first row was asked for, and there is none");
    return *begin();
  }
  T front() const&& = delete;

  // All of them in the arena, texts and bytes too. Throws: out_of_space (no_memory).
  [[nodiscard]] std::span<const T> keep(alloc::arena& into) const& {
    if (empty())
      return {};
    std::size_t bytes = 0;
    void* room = nullptr;
    if (!__builtin_mul_overflow(size(), sizeof(T), &bytes))
      room = into.allocate(bytes, alignof(T));
    auto* const all = static_cast<T*>(room);
    if (all == nullptr)
      raise_error(error::no_memory);
    std::size_t at = 0;
    for (const T& each : *this)
      ::new (all + at++) T(detail::kept_row(into, each));
    return {all, at};
  }
  [[nodiscard]] std::span<const T> keep(alloc::arena& into) && {
    return static_cast<const rows&>(*this).keep(into);
  }

private:
  detail::raw_rows came_;
  detail::places_of<T> places_{};
};

} // namespace vtr::postgres
