// Field entries for code that parses a whole head at once outside a connection (tests,
// fuzz targets, benchmarks, research harnesses): storage for the entries of any head the
// default limits admit, and the span arena over it (parser.hpp, "Field entries").
#pragma once

#include <cstddef>
#include <vtr/allocators/arena.hpp>
#include <vtr/http/parser.hpp>

namespace vtr::http::testing {

// Storage and arena for one head's field entries (and its trailers'). Each conversion to
// the arena starts it empty, so every parse given an `entries` gets the whole storage,
// and the entries of the head parsed before it are overwritten: parse one head at a time
// per object.
template <std::size_t Bytes = limits{}.max_head>
struct entries {
  alignas(field) std::byte bytes[Bytes];
  alloc::span_arena arena{bytes};
  operator alloc::span_arena&() noexcept { // NOLINT(google-explicit-constructor): an argument
    arena.reset();
    return arena;
  }
};

} // namespace vtr::http::testing
