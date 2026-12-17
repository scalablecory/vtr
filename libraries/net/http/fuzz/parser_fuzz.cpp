// Fuzzes the head parser (fed in two segments at a data-derived split, its field entries
// in an arena of a data-derived size) and the chunked decoder on whatever follows the head.
#include <cstdint>
#include <cstring>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using vtr::alloc::arena;
  static char buf[1 << 16];
  alignas(arena::fast_align) static std::byte store[arena::header_bytes + 4096];
  if (size > sizeof buf || size == 0)
    return 0;
  std::memcpy(buf, data, size);
  vtr::http::limits lim;
  lim.max_head = 4096;
  // From none to every entry the budget allows: exhaustion refuses, never truncates. The
  // arena draws on no memory past its room.
  const std::size_t room = data[size - 1] % 129 * sizeof(vtr::http::field);
  arena entries({store, arena::header_bytes + room});
  vtr::http::head_parser p;
  vtr::http::request_head h;
  const std::size_t split = data[0] % size;
  auto st = p.feed({buf, split}, lim, h, entries);
  if (st == vtr::http::head_state::incomplete)
    st = p.feed({buf, size}, lim, h, entries);
  if (st != vtr::http::head_state::complete)
    return 0;
  if (p.head_size() > size)
    __builtin_trap();
  // The budget holds: the head's bytes (after at most 8 leading empty lines) and its
  // entries; the entries are one run inside the arena.
  if (p.head_size() + std::size_t{h.field_count} * vtr::http::field_entry_bytes >
          lim.max_head + 8 ||
      std::size_t{h.field_count} * sizeof(vtr::http::field) > room)
    __builtin_trap();
  for (const auto& f : h.all_fields())
    if (f.name.data() < buf || f.value.data() + f.value.size() > buf + p.head_size())
      __builtin_trap();
  (void)h.find("host");
  if (h.body == vtr::http::framing::chunked) {
    vtr::http::chunked_decoder d;
    std::size_t at = p.head_size();
    // Feed in two pieces, as a connection would.
    const std::size_t mid = at + (size - at) / 2;
    auto r = d.feed({buf + at, mid - at}, lim);
    if (r.consumed > mid - at || r.produced > r.consumed)
      __builtin_trap();
    if (!r.failed && !r.done) {
      auto r2 = d.feed({buf + mid, size - mid}, lim);
      if (r2.consumed > size - mid || r2.produced > r2.consumed)
        __builtin_trap();
    }
    if (d.total() > lim.max_body)
      __builtin_trap();
  }
  return 0;
}
