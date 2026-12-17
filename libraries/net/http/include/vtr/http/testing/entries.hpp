// An arena for code that parses one message at a time outside a connection, or gives a
// client an arena per response (tests, fuzz targets, benchmarks, research harnesses):
// storage for a head and its trailers as the default limits admit them, bytes and field
// entries both, and an alloc::arena over it that draws on no memory past it (parser.hpp,
// "Field entries").
#pragma once

#include <cstddef>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>

namespace vtr::http::testing {

// Storage and arena for one message: its head (a copy of its bytes, when the caller makes
// one, and its field entries) and its trailers, with room for alignment padding and the
// arena's block header. Each conversion to an alloc::arena& releases it first, so every
// parse (or client receive) given an `entries` gets the whole storage, and what the
// message before it put there is overwritten: one message at a time per object. Neither
// copied nor moved: the arena points into the storage.
template <std::size_t Bytes = std::size_t{limits{}.max_head} + limits{}.max_trailer + 64>
struct entries {
  alignas(alloc::arena::fast_align) std::byte bytes[alloc::arena::header_bytes + Bytes];
  alloc::arena arena{bytes};
  operator alloc::arena&() noexcept { // NOLINT(google-explicit-constructor): an argument
    arena.release();
    return arena;
  }
};

} // namespace vtr::http::testing
