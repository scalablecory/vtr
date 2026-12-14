// Field entries in the read buffer: how the server and both clients keep a parsed head's
// entries (parser.hpp, "Field entries") in the same pool buffer as the head's bytes, with
// no table of their own.
//
// The entries go right behind the head: what was read after it (body, pipelined messages)
// moves up out of the way for the parse and back down behind the entries, so the head's
// part of the buffer is its bytes, padding to the entries' alignment, and the entries.
// For that room to exist whenever a head completes, reads stop short of the buffer's end
// by the head reserve: max_head, at most half the buffer (read_room). A head over the
// budget, or one the reserve cannot hold the entries of, is refused, never truncated.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vtr/allocators/arena.hpp>
#include <vtr/buffer/lease.hpp>

namespace vtr::http::detail {

// Where reads into `in` stop (bytes from the start of its storage): its capacity less the
// head reserve.
[[nodiscard]] inline std::uint32_t read_room(const vtr::lease& in,
                                             std::uint32_t max_head) noexcept {
  const std::uint32_t cap = in.capacity();
  return cap - std::min<std::uint32_t>(max_head, cap / 2);
}

// Where reads of a chunked body that is kept whole stop, once `decoded` bytes (the head's
// part and the body decoded so far) lead `in`: past read_room by what was decoded, as
// those bytes leave the buffer with the request, so what is read beyond the body still
// fits read_room afterwards; and short of the trailer reserve (max_trailer, at most half
// the buffer), where the trailer entries go.
[[nodiscard]] inline std::uint32_t chunked_room(const vtr::lease& in, std::size_t decoded,
                                                std::uint32_t max_head,
                                                std::uint32_t max_trailer) noexcept {
  const std::uint32_t cap = in.capacity();
  const std::uint64_t past = std::uint64_t{read_room(in, max_head)} + decoded;
  const std::uint32_t trailer_room = cap - std::min<std::uint32_t>(max_trailer, cap / 2);
  return past < trailer_room ? static_cast<std::uint32_t>(past) : trailer_room;
}

// `buffer` presenting `capacity` bytes of its storage, its region kept: a read is given
// the lease held to its room, and the whole buffer comes back after it. The storage's
// release does not depend on the capacity.
[[nodiscard]] inline vtr::lease with_capacity(vtr::lease buffer, std::uint32_t capacity) noexcept {
  if (buffer.empty() || buffer.capacity() == capacity)
    return buffer;
  const std::uint32_t offset = buffer.offset(), size = buffer.size();
  const vtr::lease::raw r = buffer.detach();
  vtr::lease out(r.storage, capacity, r.release, r.ctx);
  out.set_region(offset, size);
  return out;
}

// Calls `parse(arena)` (true when it parsed) with an arena over the room behind the
// `head_size` bytes of `in`'s region, the bytes after the head moved out of the way, then
// puts them back behind what the parse took. Returns the bytes of the region the head
// now takes (its bytes, padding and entries); 0, with `in` as it was, when parse failed.
template <class Parse>
std::size_t place_entries(vtr::lease& in, std::size_t head_size, Parse&& parse) noexcept {
  std::byte* base = in.bytes().data();
  const std::size_t rest = in.size() - head_size, spare = in.tailroom();
  if (rest && spare)
    std::memmove(base + head_size + spare, base + head_size, rest);
  alloc::span_arena entries({base + head_size, spare});
  const bool ok = parse(entries);
  const std::size_t used = ok ? entries.used() : 0;
  if (rest && spare)
    std::memmove(base + head_size + used, base + head_size + spare, rest);
  in.commit(static_cast<std::uint32_t>(used));
  return ok ? head_size + used : 0;
}

} // namespace vtr::http::detail
