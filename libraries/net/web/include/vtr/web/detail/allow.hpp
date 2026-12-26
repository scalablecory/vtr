// The Allow field values (RFC 9110 10.2.1) a table answers with, built at compile time: one
// per distinct method set of a leaf (the routes of one pattern) and one for every method the
// table routes (OPTIONS *). A 405 whose path reached one leaf sends its leaf's constant. A
// path reaches several leaves only where matching falls through (a literal's refusal tried
// again as a capture, one capture kind after another, a catch-all after either); in a table
// with two patterns that share a path (overlap.hpp) a 405's union of sets may be one no
// constant holds, which the router builds in the request's arena (write_allow). The names
// are in method-id order (table.hpp's `methods`), as write_allow writes them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/web/detail/table.hpp>

namespace vtr::web::detail {

// The Allow values of table `T` (a detail::table).
template <class T>
struct allow_values {
  // The Allow bits choose.hpp's method_ok adds for the routes T.tree.ids[first, first +
  // routes): each route's method, and HEAD with GET.
  static constexpr std::uint32_t bits_of(std::uint16_t first, std::uint16_t routes) noexcept {
    std::uint32_t bits = 0;
    for (std::uint16_t k = first; k < first + routes; ++k) {
      const std::size_t id = T::methods.find(T::infos[T::tree.ids[k]].method);
      bits |= std::uint32_t{1} << id;
      if (id == T::get_id)
        bits |= std::uint32_t{1} << T::head_id;
    }
    return bits;
  }

  static constexpr std::uint32_t every =
      T::methods.size >= 32 ? ~std::uint32_t{0} : (std::uint32_t{1} << T::methods.size) - 1;

  // The distinct sets: `every` first, then each leaf's, in the patterns' order.
  struct set_list {
    std::uint32_t at[std::size_t{T::overlap.leaves} + 1]{};
    std::size_t size = 0;
    constexpr void add(std::uint32_t bits) noexcept {
      for (std::size_t i = 0; i < size; ++i)
        if (at[i] == bits)
          return;
      at[size++] = bits;
    }
  };
  static constexpr set_list all_sets = [] {
    set_list out{};
    out.add(every);
    for (std::uint16_t i = 0; i < T::overlap.leaves; ++i)
      out.add(bits_of(T::overlap.first[i], T::overlap.routes[i]));
    return out;
  }();
  static constexpr std::size_t count = all_sets.size;

  // Whether a path may reach more than one leaf.
  static constexpr bool unions = [] {
    for (const bool shared : T::overlap.shared)
      if (shared)
        return true;
    return false;
  }();

  // The length of the value of `bits`: the names, ", " between them.
  static constexpr std::size_t length_of(std::uint32_t bits) noexcept {
    std::size_t size = 0;
    for (std::size_t i = 0; i < T::methods.size; ++i)
      if (bits & (std::uint32_t{1} << i))
        size += (size == 0 ? 0 : 2) + T::methods.at[i].size();
    return size;
  }
  static constexpr std::size_t text_size = [] {
    std::size_t size = 0;
    for (std::size_t s = 0; s < count; ++s)
      size += length_of(all_sets.at[s]);
    return size;
  }();

  // The sets and their values, one after another: value s is text[from[s], from[s + 1]).
  struct values_t {
    std::uint32_t bits[count]{};
    std::uint16_t from[count + 1]{};
    char text[text_size]{};
  };
  static constexpr values_t values = [] {
    values_t out{};
    std::size_t at = 0;
    for (std::size_t s = 0; s < count; ++s) {
      out.bits[s] = all_sets.at[s];
      out.from[s] = static_cast<std::uint16_t>(at);
      for (std::size_t i = 0; i < T::methods.size; ++i) {
        if (!(all_sets.at[s] & (std::uint32_t{1} << i)))
          continue;
        if (at != out.from[s]) {
          out.text[at++] = ',';
          out.text[at++] = ' ';
        }
        for (const char c : T::methods.at[i])
          out.text[at++] = c;
      }
    }
    out.from[count] = static_cast<std::uint16_t>(at);
    return out;
  }();

  static constexpr std::string_view value(std::size_t s) noexcept {
    return {values.text + values.from[s], std::size_t{values.from[s + 1]} - values.from[s]};
  }

  // The constant value of `bits`, or an empty view when no leaf's set (nor `every`) is it,
  // which only a table with `unions` can be asked for: without, the last set is not
  // compared (a table with one set compares none).
  static std::string_view find(std::uint32_t bits) noexcept {
    constexpr std::size_t compared = unions ? count : count - 1;
    for (std::size_t s = 0; s < compared; ++s)
      if (values.bits[s] == bits)
        return value(s);
    return unions ? std::string_view{} : value(count - 1);
  }
  // OPTIONS *'s value: every method the table routes.
  static constexpr std::string_view all() noexcept { return value(0); }
};

} // namespace vtr::web::detail
