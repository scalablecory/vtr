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

// So many elements, each T{}. Throws: out_of_space.
template <class T>
std::span<T> list_of(alloc::arena& arena, std::size_t count) {
  const auto made = arena.make_array<T>(count);
  if (count != 0 && !made)
    raise<out_of_space>();
  return made;
}

// The parts, texts and whole numbers, one behind the other. Throws: out_of_space.
std::string_view joined(alloc::arena& arena, const auto&... parts) {
  alloc::arena_vector<char> out(arena);
  const auto add = [&](const auto& part) {
    if constexpr (requires { charconv::digits(part); })
      return out.append(charconv::digits(part).view());
    else
      return out.append(std::string_view(part));
  };
  if (!(add(parts) && ...))
    raise<out_of_space>();
  return {out.data(), out.size()};
}

} // namespace shop
