// What a call makes for its answer, in the request's arena: lists, texts, and tasks that run at the
// same time. The shop also runs where there is no std::vector and no std::string (image.cpp).
#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_vector.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all_range.hpp>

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

// Runs `make(0)` to `make(count - 1)`, tasks that return nothing, at the same time. Throws: what
// the first of them threw that did, when all have ended; out_of_space.
template <class Make>
task<void> all_at_once(alloc::arena& arena, std::size_t count, Make make) {
  using one = task<void>;
  auto* const first = static_cast<one*>(arena.allocate(count * sizeof(one), alignof(one)));
  if (count != 0 && first == nullptr)
    raise<out_of_space>();
  struct holder {
    std::span<one> all;
    ~holder() { std::destroy(all.begin(), all.end()); }
  };
  std::uninitialized_value_construct_n(first, count);
  const holder tasks{{first, count}};
  for (std::size_t i = 0; i < count; ++i)
    tasks.all[i] = make(i);
  co_await when_all(tasks.all);
}

} // namespace shop
