// What a call makes for its answer, in the request's arena: lists and texts. The shop also runs
// where there is no std::vector and no std::string (image.cpp).
#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_vector.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>

namespace shop {

using namespace vtr;

// So many elements, each T{}.
template <class T>
std::span<T> list_of(alloc::arena& arena, std::size_t count) {
  return arena.make_array<T>(count);
}

// The parts, texts and whole numbers, one behind the other.
std::string_view joined(alloc::arena& arena, const auto&... parts) {
  alloc::arena_vector<char> out(arena);
  const auto add = [&](const auto& part) {
    if constexpr (requires { charconv::digits(part); })
      out.append(charconv::digits(part).view());
    else
      out.append(std::string_view(part));
  };
  (add(parts), ...);
  return {out.data(), out.size()};
}

} // namespace shop
