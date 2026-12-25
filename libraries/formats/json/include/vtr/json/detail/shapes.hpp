// The containers that a described type may have, told apart by what they can do: this header
// names no container and includes none, so a program without a heap pays nothing for them.
// A class of the program's own with the same calls is taken as well.
#pragma once

#include <concepts>
#include <cstddef>

namespace vtr::json::detail {

// Text that owns its bytes and grows: `std::string`, `std::pmr::string`.
template <class M>
concept growing_text = std::same_as<typename M::value_type, char> &&
                       requires(M& m, const M& c, const char* from, std::size_t n) {
                         m.assign(from, n);
                         m.resize(n);
                         { m.data() } -> std::same_as<char*>;
                         { c.size() } -> std::convertible_to<std::size_t>;
                         { c.capacity() } -> std::convertible_to<std::size_t>;
                       };

// A list that owns its elements and takes room for a given number of them at once:
// `std::vector`, `std::pmr::vector`.
template <class M>
concept growing_list = !growing_text<M> && !std::same_as<typename M::value_type, char> &&
                       requires(M& m, const M& c, typename M::value_type element, std::size_t n) {
                         m.reserve(n);
                         m.emplace_back();
                         m.push_back(static_cast<typename M::value_type &&>(element));
                         m.clear();
                         m.back();
                         c.begin();
                         c.end();
                         { c.size() } -> std::convertible_to<std::size_t>;
                         { c.capacity() } -> std::convertible_to<std::size_t>;
                       };

// A map from texts, sorted by them, with each name once: `std::map<std::string, T>`.
template <class M>
concept sorted_map = growing_text<typename M::key_type> && requires(M& m, const M& c) {
  typename M::mapped_type;
  typename M::key_compare;
  m.try_emplace(typename M::key_type{});
  m.clear();
  { c.size() } -> std::convertible_to<std::size_t>;
};

// A map that finds its names by a hash: a peer who chooses the names can make all of them
// collide, so none is read (read.hpp's message says what to take instead).
template <class M>
concept hashed_map = requires {
  typename M::hasher;
  typename M::mapped_type;
};

} // namespace vtr::json::detail
