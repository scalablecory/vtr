// The oracle of request_parser (vtr/http/request_parser.hpp): head_parser, the parser it
// must equal. Each side's result is reduced to an `outcome` of owned values (strings copied
// out), so request_parser over any split of an input compares with == against head_parser
// over the whole input. Used by fuzz/request_parser_fuzz.cpp and
// tests/http_request_parser_test.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/request_parser.hpp>

namespace vtr::http::fuzzing {

// What a parse of a request head gave, as values.
struct outcome {
  enum class state : std::uint8_t { incomplete, complete, failed };
  state result = state::incomplete;
  std::uint16_t status = 0; // failed: the status and reason
  std::string reason;
  std::size_t head_size = 0; // complete: the rest
  std::string method, target, host;
  std::uint8_t version_minor = 0;
  std::uint8_t body = 0;
  std::uint64_t content_length = 0;
  bool keep_alive = false, expect_continue = false;
  std::vector<std::pair<std::string, std::string>> fields;
  bool operator==(const outcome&) const = default;
};

// An arena over a heap room of `bytes` after its header, so what fits its first block is what the
// caller chose; it takes more from the heap behind that.
class exact_arena {
public:
  explicit exact_arena(std::size_t bytes)
      : room_(alloc::arena::header_bytes + bytes), arena_({room_.memory, room_.size}, &more_) {}
  alloc::arena& arena() noexcept { return arena_; }

private:
  // The heap room, given back after the arena (declared before it) is destroyed.
  struct room {
    static constexpr std::align_val_t align{alloc::arena::fast_align};
    std::size_t size;
    std::byte* memory;
    explicit room(std::size_t bytes)
        : size(bytes), memory(static_cast<std::byte*>(::operator new(bytes, align))) {}
    room(const room&) = delete;
    room& operator=(const room&) = delete;
    ~room() { ::operator delete(memory, align); }
  };
  room room_;
  alloc::arena_memory more_{};
  alloc::arena arena_;
};

// Room enough for every allocation either parser makes for a head within `max_head`: the
// entries (at most max_head / field_entry_bytes, in blocks that double and may move) and
// the copies of tokens cut by seams (at most four times the head's bytes).
constexpr std::size_t plenty_for(std::uint32_t max_head) noexcept {
  return 16 * std::size_t{max_head} + 1024;
}

inline void copy_head(const request_head& h, outcome& out) {
  out.method = h.method;
  out.target = h.target;
  out.host = h.host;
  out.version_minor = h.version_minor;
  out.body = static_cast<std::uint8_t>(h.body);
  out.content_length = h.content_length;
  out.keep_alive = h.keep_alive;
  out.expect_continue = h.expect_continue;
  for (const field& f : h.all_fields())
    out.fields.emplace_back(f.name, f.value);
}

// head_parser over the whole input in one call, its entries in `room` bytes.
inline outcome by_head_parser(std::span<const char> input, std::uint32_t max_head,
                              std::size_t room) {
  exact_arena entries(room);
  limits lim;
  lim.max_head = max_head;
  head_parser p;
  request_head h;
  outcome out;
  switch (p.feed(input, lim, h, entries.arena())) {
  case head_state::incomplete:
    break;
  case head_state::failed:
    out.result = outcome::state::failed;
    out.status = p.error().status;
    out.reason = p.error().reason;
    break;
  case head_state::complete:
    out.result = outcome::state::complete;
    out.head_size = p.head_size();
    copy_head(h, out);
    break;
  }
  return out;
}

// request_parser over a list of buffers (vtr/parse/seam.hpp's run_segments), its entries
// and copies in `room` bytes.
inline outcome by_request_parser(std::span<const std::span<const char>> buffers,
                                 std::uint32_t max_head, std::size_t room) {
  exact_arena arena(room);
  limits lim;
  lim.max_head = max_head;
  request_head h;
  request_parser p(h, lim, arena.arena());
  parse::position at;
  outcome out;
  switch (p.feed(buffers, at)) {
  case parse::status::need_more:
  case parse::status::yielded:
    break;
  case parse::status::failed:
    out.result = outcome::state::failed;
    out.status = p.error().status;
    out.reason = p.error().reason;
    break;
  case parse::status::done:
    out.result = outcome::state::complete;
    out.head_size = p.head_size();
    copy_head(h, out);
    break;
  }
  return out;
}

} // namespace vtr::http::fuzzing
