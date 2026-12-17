// What a router does with a request-target: split it, decode each path segment (into the
// request's arena only when it has an escape), find a query parameter, and normalize the
// target to compare it with another. Prints each step; exits 1 if any gives the wrong
// answer.
#include <array>
#include <cstdio>
#include <vtr/arena/arena.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/uri/uri.hpp>

using namespace vtr;

int main() {
  // The request's arena, in a server (over the composition's arena_memory there); here
  // over a room of the caller's.
  alignas(alloc::arena::fast_align) std::array<std::byte, 256> room{};
  alloc::arena arena(room);

  const auto target = uri::parse_target("/hello/caf%C3%A9/./menu?lang=fr&q=a+b", "GET");
  if (!target)
    return 1;
  for (const std::string_view raw : uri::path_segments(target->ref.path)) {
    const auto seg = uri::decode(raw, arena);
    if (!seg)
      return 1; // a server answers 400 (invalid_escape) or 500 (no_room)
    std::printf("segment \"%.*s\"\n", static_cast<int>(seg->size()), seg->data());
  }
  const auto q = uri::query_params(target->ref.query).find("q");
  if (!q)
    return 1;
  const auto value = uri::decode(q->value, arena, uri::plus::space);
  if (!value || *value != "a b")
    return 1;
  std::printf("q = \"%.*s\"\n", static_cast<int>(value->size()), value->data());

  const auto norm = uri::normalize("HTTP://Example.COM:80/a/./b/../%7euser", arena);
  if (!norm || *norm != "http://example.com/a/~user")
    return 1;
  std::printf("normalized %.*s\n", static_cast<int>(norm->size()), norm->data());
  return 0;
}
