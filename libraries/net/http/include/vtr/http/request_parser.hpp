// The HTTP/1.1 request head (RFC 9112 2 to 5, RFC 9110 5 and 7.2) as a parse kernel
// (vtr/parse/kernel.hpp): one pass over the bytes, resumable at any byte, run over pointers
// into one buffer or, for a decision across two buffers, over the seam iterator
// (vtr/parse/seam.hpp). It gives head_parser's result and refusals (parser.hpp) for every
// input and every way of cutting it into buffers.
//
// request_kernel decides the syntax and hands tokens to a sink; request_builder is the sink
// that makes a request_head of them. A token is a view into the bytes fed while its pieces
// are adjacent in memory (one buffer, or a buffer that grew in place); a token whose pieces
// lie in two buffers is copied into the request's arena, the one copy (a value cut by a
// seam reaches the caller whole, as HTTP/2's decoded fields do). The field entries come from
// the same arena in blocks that double, and each field's meaning (Content-Length,
// Transfer-Encoding, Host, Connection, Expect) is applied as the field ends.
// request_parser holds the two and the calls a caller makes.
//
// The order of refusals is head_parser's, though a single pass does not meet faults in that
// order: a head over max_head is refused before any error in it (414 when the request line
// alone does not fit, else 431), a request-line error before the entry budget, the entry
// budget (max_head counts the head's bytes and field_entry_bytes per line feed, as
// head_parser counts them) before a field error, and the checks of the whole head (Host, the
// target's form, the framing) last. The kernel therefore records the first error, finishes
// the head in a per-byte skip state that finds its end, its first CR LF and its line feeds,
// and refuses once the head has ended or has passed max_head. A well-formed head never
// enters that state.
//
// Strict framing, as head_parser's: CR LF line endings only, no obs-fold, no whitespace
// between a field name and its colon, one Content-Length value (repeats must agree),
// Transfer-Encoding only as exactly "chunked" and never with Content-Length, exactly one Host
// in HTTP/1.1, and at most four empty lines before the request line (RFC 9112 2.2).
//
// A refusal is a value (decision 0096 item 4.3: a client sends one per request). Nothing
// here throws or allocates outside the arena; the arena refusing is a 431, as for
// head_parser, and the caller tells it from a head over its budget by arena_stats::refusals.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/parse/kernel.hpp>
#include <vtr/parse/seam.hpp>

namespace vtr::http {

// Why a head was refused: the HTTP status to answer with and a static description.
// `reason` is null for no refusal. `at` orders refusals found in one pass (this header's
// comment).
struct refusal {
  // Where in the order of refusals this one falls, earliest first; `head` is also the stage
  // of the refusals the kernel returns at once (too large, leading empty lines).
  enum class stage : std::uint8_t { request_line, entries, field, head };
  std::uint16_t status = 0;
  const char* reason = nullptr;
  stage at = stage::head;
  explicit operator bool() const noexcept { return reason != nullptr; }
};

// The sink request_kernel hands its tokens to (request_builder is the one this library
// has). Pieces of one token arrive in order with `last` false until its final piece, which
// may be empty; a piece never crosses a seam. A non-empty return refuses the head (the
// kernel then finishes it in its skip state and refuses by stage).
template <class S>
concept request_sink =
    requires(S& s, std::span<const char> piece, bool last, unsigned digit, std::size_t count) {
      { s.method(piece, last) } -> std::same_as<refusal>;
      { s.target(piece, last) } -> std::same_as<refusal>;
      { s.version(digit, digit) } -> std::same_as<refusal>;
      { s.name(piece, last) } -> std::same_as<refusal>;
      { s.value(piece, last) } -> std::same_as<refusal>;
      // Whether `count` field entries fit beside a head of `count` bytes (the entry budget).
      { s.entries_fit(count, count) } -> std::same_as<bool>;
      // After the request line, over pointers: `count` bytes follow it in the buffer (a hint
      // for the field entries' first block; they may hold more than the head).
      s.fields_ahead(count);
      // The checks of the whole head, once it ended.
      { s.finish() } -> std::same_as<refusal>;
    };

// The request head's grammar state: one per request (reset() for the next). run() is the
// kernel (vtr/parse/kernel.hpp); its lookahead is 2 bytes (a CR and the byte after it), 10
// at the version ("HTTP/1.1" CR LF). The body is in detail/request_kernel.hpp.
class request_kernel {
public:
  explicit request_kernel(const limits& lim) noexcept : max_head_(lim.max_head) {}

  // Runs from `pos` towards `end`: done with `pos` just past the head's empty line, failed
  // (error() says why), need_more with every byte before `pos` decided, or yielded (only
  // over an iterator whose yield_now() turned true). Calls after done or failed return the
  // same status and do nothing. What the sink throws passes through (request_builder throws
  // nothing).
  template <class It, class End, request_sink Sink>
  parse::status run(It& pos, End end, Sink& sink);

  // Once done: the head's bytes, leading empty lines included.
  [[nodiscard]] std::size_t head_size() const noexcept { return seen_; }
  // Once failed: the refusal.
  [[nodiscard]] const refusal& error() const noexcept { return error_; }
  void reset() noexcept { *this = request_kernel(max_head_); }

private:
  explicit request_kernel(std::uint32_t max_head) noexcept : max_head_(max_head) {}

  enum class state : std::uint8_t {
    lead,
    method,
    target,
    version,
    line_start,
    name,
    value,
    skip,
    done,
    failed
  };
  // How the pending refusal of a request-line error is chosen in the skip state: "invalid
  // method" or "invalid request target" when the line holds a space after the bad byte,
  // "malformed request line" when it ends first.
  enum class pending_line : std::uint8_t { none, method, target };
  // What a state's step asks run() to do next: run the next step (go), or return:
  // need_more without the size check (wait), need_more or too large (pause), the head's
  // end checks (head_end), yielded, or failed (the step refused).
  enum class step : std::uint8_t { go, wait, pause, head_end, yield, failed };

  // One step per state (detail/request_kernel.hpp); `base` is where this run() started.
  template <class It, class End>
  step lead(It& pos, End end) noexcept;
  template <class Class, pending_line Which, class It, class End, class Sink>
  step request_token(It& pos, End end, Sink& sink);
  template <class It, class End, class Sink>
  step version(It& pos, End end, Sink& sink, const It& base);
  template <class It, class End>
  step line_start(It& pos, End end) noexcept;
  template <class It, class End, class Sink>
  step name(It& pos, End end, Sink& sink);
  template <class It, class End, class Sink>
  step value(It& pos, End end, Sink& sink);
  template <class It, class End>
  step skip(It& pos, End end, const It& base) noexcept;

  template <class It, class End>
  parse::status pause(const It& pos, End end) noexcept;
  template <class Sink>
  parse::status end_of_head(Sink& sink);
  parse::status refuse(refusal r) noexcept;
  parse::status too_large() noexcept;
  void defer(refusal r, std::uint8_t matched) noexcept;
  [[nodiscard]] std::size_t head_bytes() const noexcept { return seen_ - lead_; }

  std::uint32_t max_head_;
  state state_ = state::lead;
  std::uint8_t matched_ = 0; // the skip state's progress through CR LF CR LF (0 to 3)
  pending_line line_ = pending_line::none;
  bool skipped_ = false;            // the skip state was entered: lines_ counts its line feeds
  std::size_t seen_ = 0;            // bytes decided, leading empty lines included (at a return)
  std::size_t lead_ = 0;            // bytes of leading empty lines
  std::size_t token_ = 0;           // bytes of the current token so far (method, target, name)
  std::size_t line_end_ = SIZE_MAX; // offset of the first CR LF after the empty lines, or none
  std::size_t lines_ = 0;           // field lines ended, plus line feeds in the skip state
  refusal error_{};                 // the first error, then the refusal
};

// The sink that makes a request_head (this header's comment). `out` and `arena` must
// outlive it. Strings in `out` are views into the bytes fed, which must stay where they are
// (or be moved with rebase()) for as long as `out` is used, or copies in `arena`; the
// entries are in `arena`. The copies of a head within max_head take at most four times its
// bytes.
class request_builder {
public:
  request_builder(request_head& out, const limits& lim, alloc::arena& arena) noexcept;

  refusal method(std::span<const char> piece, bool last) noexcept;
  refusal target(std::span<const char> piece, bool last) noexcept;
  refusal version(unsigned major, unsigned minor) noexcept;
  refusal name(std::span<const char> piece, bool last) noexcept;
  refusal value(std::span<const char> piece, bool last) noexcept;
  bool entries_fit(std::size_t lines, std::size_t head_bytes) noexcept;
  void fields_ahead(std::size_t bytes) noexcept { ahead_ = bytes; }
  refusal finish() noexcept;

  // The bytes fed so far moved from [from, from + size) to `to` (a caller that moves or
  // copies the buffer it parses in): every view into the old range, in `out` and of the
  // token in progress, moves with them. Copies in the arena stay.
  void rebase(const char* from, std::size_t size, const char* to) noexcept;

private:
  enum class joined : std::uint8_t { partial, whole, full };
  // The whole token once `last`: a view of the input (pieces adjacent in memory) or a copy
  // in the arena (whole); partial while it continues; full when the token passes max_head
  // or the arena refuses.
  joined whole(std::span<const char> piece, bool last, std::string_view& out_token) noexcept;
  joined join_copy(std::span<const char> piece) noexcept;
  refusal add_field(std::string_view name, std::string_view value) noexcept;
  // Room for more entries (src/request_parser.cpp): false, and entries_failed_ set, when
  // the arena cannot hold one more or the count its type.
  bool grow_entries() noexcept;
  refusal special_field(std::string_view name, std::string_view value) noexcept;
  // The request line's checks of the target (its characters are the kernel's).
  [[nodiscard]] refusal target_form() const noexcept;

  request_head* out_;
  std::uint32_t max_head_;
  std::uint64_t max_body_;
  alloc::arena* arena_;
  // The token in progress across pieces: its bytes so far at token_ (in the input while
  // its pieces are adjacent, else in a copy of join_room_ bytes in the arena: copied_).
  const char* token_ = nullptr;
  std::size_t token_size_ = 0;
  std::size_t join_room_ = 0;
  bool joining_ = false;
  bool copied_ = false;
  field* run_ = nullptr;        // the entries, out_->field_count of them, contiguous
  std::uint32_t room_ = 0;      // entries run_ has room for (grow_entries changes it)
  std::size_t ahead_ = 0;       // bytes after the request line when it ended (fields_ahead)
  std::string_view name_;       // the current field's name, once whole
  bool entries_failed_ = false; // the arena refused (or the count reached its type's limit)
  bool have_length_ = false, have_te_ = false, chunked_ = false, after_chunked_ = false,
       te_other_ = false; // Content-Length and Transfer-Encoding as seen so far
  unsigned hosts_ = 0;    // Host fields seen
};

// A request_kernel and a request_builder together: one per request.
class request_parser {
public:
  // As request_builder's constructor.
  request_parser(request_head& out, const limits& lim, alloc::arena& arena) noexcept
      : kernel_(lim), builder_(out, lim, arena) {}

  // Parses `bytes`, the next bytes of the head: those after what earlier calls consumed
  // (`out_consumed`, advanced here by what this call decided). A contiguous run with
  // pointers.
  parse::status feed(std::span<const char> bytes, std::size_t& out_consumed) noexcept {
    const char* pos = bytes.data();
    const parse::status s = kernel_.run(pos, bytes.data() + bytes.size(), builder_);
    out_consumed += static_cast<std::size_t>(pos - bytes.data());
    return s;
  }
  // Parses a list of buffers from `at` (vtr/parse/seam.hpp's run_segments): call again
  // from `at` once more buffers are appended to the list.
  parse::status feed(std::span<const std::span<const char>> buffers, parse::position& at) noexcept {
    return parse::run_segments(kernel_, buffers, builder_, at);
  }
  // As request_builder::rebase.
  void rebase(const char* from, std::size_t size, const char* to) noexcept {
    builder_.rebase(from, size, to);
  }
  // Once done: the head's bytes, leading empty lines included.
  [[nodiscard]] std::size_t head_size() const noexcept { return kernel_.head_size(); }
  // Once failed: the status to answer with and why.
  [[nodiscard]] parse_error error() const noexcept {
    return {kernel_.error().status, kernel_.error().reason};
  }

private:
  request_kernel kernel_;
  request_builder builder_;
};

} // namespace vtr::http

#include <vtr/http/detail/request_builder.hpp>
#include <vtr/http/detail/request_kernel.hpp>
