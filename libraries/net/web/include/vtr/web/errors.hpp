// Error handlers: what answers a request whose handler threw (decision 0105).
//
// The server's handler boundary (http's server.hpp, decision 0096 item 19) catches what a
// handler throws before its response head went out, counts it, calls the router's
// on_failure, and answers a bare 500 with an empty body. A router whose state holds an
// error handler (the first state object of a type that satisfies `error_handler`) answers
// instead with what that handler writes: the router gets http's `failure_response` member,
// which calls it. Without one the router has no such member, and none of this file's code
// is linked.
//
// An error handler is given the request's head, the exception (nullptr for a thrown type
// not derived from std::exception) and the response, emptied to a 500. It runs inside the
// boundary's catch, on the connection's core: it must not throw (it is noexcept) or
// suspend, and does no I/O; what it writes and sets goes out as any response does, the
// connection kept by the usual rules. It sees every failure the boundary catches before
// the head; a failure after the head aborts the stream and reaches only on_failure.
//
// `basic_error_page<Symbols>` is the default: the standard 500 page, HTML or plain text by
// the request's Accept, with the exception's dynamic type, its code and domain (a
// vtr::failure), its what(), and the stack trace of its throw (throw-trace), each frame
// named by `Symbols` and, where `Symbols` can tell, marked as the application's or the
// platform's. An exception thrown by std::throw_with_nested is named by the class it was
// made around, and the exceptions it was thrown while handling follow, each with its own
// trace, the frames it shares with the trace above it said in one line (decision 0107 item 8).
// Every text from the exception or the request is HTML-escaped. Each
// web host names its own as `web::error_page`; an application opts in by passing one
// among its state (`web::run<Api>(state, web::error_page{})`), and never by default: a
// page with a server's internals must not reach every client. A program that passes it is
// linked with throw-trace's capture (`vtr_app(... TRACES)`), or its link fails.
#pragma once

#include <concepts>
#include <cstdint>
#include <exception>
#include <span>
#include <string_view>
#include <vtr/http/server.hpp>

namespace vtr::web {

// What answers a handler's failure (the header comment).
template <class H>
concept error_handler = requires(H& handler, const http::request_head& head,
                                 const std::exception* thrown, http::response& rs) {
  { handler.answer_failure(head, thrown, rs) } noexcept;
};

// How a page names what a trace and an exception hold: `function_at` writes into `out` the
// name of the function holding the return address `pc` and sets `out_offset` to pc's
// offset in it, or returns empty when it cannot; `type_name` writes the readable name of
// the type whose mangled name (std::type_info::name) is `mangled`, or returns it as is.
// Neither throws; both return views of `out` or of static text. A source may also have
// `image(out)`, a line naming the program's build and where it is loaded
// (web_host::image_symbols: "build <id> at 0x<start>"), which the page prints as its
// "image:" line, so tools/symbolize/symbolize.py can name the trace from the program's ELF;
// and `origin_at(pc)`, whose code the frame at return address `pc` is (`frame_origin`),
// which the page marks: application frames with a `*` (shaded in HTML, where the platform's
// are folded). For the application's lines it may have `place_at(pc, level, out)`, the file and
// line of the call that returns to `pc` ("hello.cpp:104"), or empty, which the page shows with
// the name of the application's function there (for an awaited coroutine it asks with the byte
// after its destroy function's start: the line where the coroutine begins); `source_at(pc,
// level)`, the text of that line, static, or empty; and `inlined_at(pc, level, out)`, the name
// of an application's function that the compiler inlined at that call, which the page shows as
// a call of its own: `level` 0 is the innermost, and past the last the name is empty, while
// the place and the text are those in the function that holds the call.
template <class S>
concept symbol_source = requires(std::uintptr_t pc, std::span<char> out, std::uintptr_t& out_offset,
                                 const char* mangled) {
  { S::function_at(pc, out, out_offset) } noexcept -> std::same_as<std::string_view>;
  { S::type_name(mangled, out) } noexcept -> std::same_as<std::string_view>;
};

// Whose code a frame is (decision 0107 item 10): the application's own (its sources), or
// the platform's (the libraries, the host, the runtime: everything else, and a frame no
// function holds); `unclassed` when the source cannot tell, for which the page marks
// nothing.
enum class frame_origin : std::uint8_t { unclassed, platform, application };

// Symbols for a host that has none: frames are shown as addresses, types by their mangled
// names.
struct no_symbols {
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    (void)pc;
    (void)out;
    (void)out_offset;
    return {};
  }
  static std::string_view type_name(const char* mangled, std::span<char> out) noexcept {
    (void)out;
    return mangled;
  }
};

namespace detail {
// `symbol_source`'s functions, so the page is not a template over the source (src/).
struct page_symbols {
  std::string_view (*function_at)(std::uintptr_t, std::span<char>, std::uintptr_t&) noexcept;
  std::string_view (*type_name)(const char*, std::span<char>) noexcept;
  // The source's `image`, or null when it has none.
  std::string_view (*image)(std::span<char>) noexcept = nullptr;
  // The source's `origin_at`, or null when it has none.
  frame_origin (*origin_at)(std::uintptr_t) noexcept = nullptr;
  // The source's `inlined_at` and `place_at`, or null when it has none.
  std::string_view (*inlined_at)(std::uintptr_t, std::uint32_t, std::span<char>) noexcept = nullptr;
  std::string_view (*place_at)(std::uintptr_t, std::uint32_t, std::span<char>) noexcept = nullptr;
  // The source's `source_at`, or null when it has none or the page leaves the lines out.
  std::string_view (*source_at)(std::uintptr_t, std::uint32_t) noexcept = nullptr;
};
// `S::image`, or null.
template <class S>
constexpr auto image_of() noexcept -> std::string_view (*)(std::span<char>) noexcept {
  if constexpr (requires(std::span<char> out) {
                  { S::image(out) } noexcept -> std::same_as<std::string_view>;
                })
    return &S::image;
  else
    return nullptr;
}
// `S::origin_at`, or null.
template <class S>
constexpr auto origin_of() noexcept -> frame_origin (*)(std::uintptr_t) noexcept {
  if constexpr (requires(std::uintptr_t pc) {
                  { S::origin_at(pc) } noexcept -> std::same_as<frame_origin>;
                })
    return &S::origin_at;
  else
    return nullptr;
}
// `S::inlined_at`, or null.
template <class S>
constexpr auto inlined_of() noexcept
    -> std::string_view (*)(std::uintptr_t, std::uint32_t, std::span<char>) noexcept {
  if constexpr (requires(std::uintptr_t pc, std::uint32_t level, std::span<char> out) {
                  { S::inlined_at(pc, level, out) } noexcept -> std::same_as<std::string_view>;
                })
    return &S::inlined_at;
  else
    return nullptr;
}
// `S::place_at`, or null.
template <class S>
constexpr auto place_of() noexcept
    -> std::string_view (*)(std::uintptr_t, std::uint32_t, std::span<char>) noexcept {
  if constexpr (requires(std::uintptr_t pc, std::uint32_t level, std::span<char> out) {
                  { S::place_at(pc, level, out) } noexcept -> std::same_as<std::string_view>;
                })
    return &S::place_at;
  else
    return nullptr;
}
// Whether `S` has a `source_at`.
template <class S>
concept has_source_lines = requires(std::uintptr_t pc, std::uint32_t level) {
  { S::source_at(pc, level) } noexcept -> std::same_as<std::string_view>;
};
// The default page (src/error_page.cpp): writes it into `rs`, with the source lines of the
// application's frames when `source_lines`. Two instantiations are there: `Source` false has
// none of the code that shows them. Hidden, so that a program that exports its symbols (a
// Linux process with the page) does not keep the one it does not call.
template <bool Source>
[[gnu::visibility("hidden")]]
void write_error_page(const http::request_head& head, const std::exception* thrown,
                      http::response& rs, const page_symbols& symbols, bool source_lines) noexcept;
extern template void write_error_page<true>(const http::request_head&, const std::exception*,
                                            http::response&, const page_symbols&, bool) noexcept;
extern template void write_error_page<false>(const http::request_head&, const std::exception*,
                                             http::response&, const page_symbols&, bool) noexcept;
// The page named by `Symbols`; `Source`: its `source_at` too.
template <class Symbols, bool Source>
void answer_with_page(const http::request_head& head, const std::exception* thrown,
                      http::response& rs, bool source_lines) noexcept {
  static constexpr page_symbols symbols = [] {
    page_symbols from{.function_at = &Symbols::function_at,
                      .type_name = &Symbols::type_name,
                      .image = image_of<Symbols>(),
                      .origin_at = origin_of<Symbols>(),
                      .inlined_at = inlined_of<Symbols>(),
                      .place_at = place_of<Symbols>()};
    if constexpr (Source)
      from.source_at = &Symbols::source_at;
    return from;
  }();
  write_error_page<Source>(head, thrown, rs, symbols, source_lines);
}
} // namespace detail

// The default error handler: the standard 500 page (the header comment). Its body is
// bounded: each trace has at most throw_trace::max_frames lines, each line is cut at a fixed
// length, and at most three causes are shown. A page longer than the response buffer goes
// on into further buffers (http::response::write); when none is left for a piece (out of
// memory), the page is replaced by its title and a line saying it was left out, never sent
// with pieces missing.
//
// Its two fields are the application's to set at any time on the server's core, before it
// runs or from a handler that takes the page by reference (`web::error_page&`). They are read
// when a handler has failed and its answer is written, which does not suspend: a request under
// way that fails later is answered by the new values, and no page is half of each.
//
// They are plain values: a page belongs to one executor. A web host has one, so its page is one
// object. A program that builds a router for each of several cores gives each router a page of
// its own (one shared by them is a data race), and a change reaches the requests of that
// router alone.
template <symbol_source Symbols = no_symbols>
struct basic_error_page {
  // The page names the functions of a trace: a router that has it then calls each handler from
  // a function of its own (detail/invoke.hpp), so that a throw is always known to be its.
  static constexpr bool names_functions = !std::same_as<Symbols, no_symbols>;
  bool shown = true;        // false: the bare 500, as a program without the page answers
  bool source_lines = true; // false: no text of the application's source, in HTML or text

  void answer_failure(const http::request_head& head, const std::exception* thrown,
                      http::response& rs) noexcept {
    if (shown)
      detail::answer_with_page<Symbols, detail::has_source_lines<Symbols>>(head, thrown, rs,
                                                                           source_lines);
  }
};

// The same page in a program that is to hold none of its source: neither the code that shows
// the lines is linked, nor does tools/image-builder/trace_names.py write their text into the
// program (it does when the program has `Symbols::source_at`, which only basic_error_page
// names). So it has no field for them.
template <symbol_source Symbols = no_symbols>
struct basic_error_page_without_source {
  static constexpr bool names_functions = !std::same_as<Symbols, no_symbols>; // likewise
  bool shown = true;                                                          // basic_error_page's

  void answer_failure(const http::request_head& head, const std::exception* thrown,
                      http::response& rs) noexcept {
    if (shown)
      detail::answer_with_page<Symbols, false>(head, thrown, rs, false);
  }
};

} // namespace vtr::web
