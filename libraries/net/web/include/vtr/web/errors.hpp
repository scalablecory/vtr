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
// made around, and its causes follow under "caused by", each with its own trace, the
// frames it shares with the trace above it said in one line (decision 0107 item 8).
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
// which the page marks: application frames with a `*` (shaded in HTML); in HTML the
// platform's are muted, and two or more of them in a row folded; and `place_at(pc, out)`,
// where the call that returns to `pc` stands in the application's sources (`frame_place`),
// which the page shows after the name of an application's frame; a frame of the platform's
// into which one of the application's functions is inlined counts as the application's, that
// function named first. For an awaited coroutine the page asks with the byte after its destroy
// function's start: the line where the coroutine begins.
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

// Where a frame stands in the application's sources (a source's `place_at`): the file and
// line, "hello.cpp:104", empty when the source does not know; and, when the compiler inlined a
// function of the application's there, that function, in which the line then lies; and the
// text of the line, empty when the source does not have it.
struct frame_place {
  std::string_view inlined;
  std::string_view at;
  std::string_view source;
};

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
// `symbol_source`'s two functions, so the page is one non-template function (src/).
struct page_symbols {
  std::string_view (*function_at)(std::uintptr_t, std::span<char>, std::uintptr_t&) noexcept;
  std::string_view (*type_name)(const char*, std::span<char>) noexcept;
  // The source's `image`, or null when it has none.
  std::string_view (*image)(std::span<char>) noexcept = nullptr;
  // The source's `origin_at`, or null when it has none.
  frame_origin (*origin_at)(std::uintptr_t) noexcept = nullptr;
  // The source's `place_at`, or null when it has none.
  frame_place (*place_at)(std::uintptr_t, std::span<char>) noexcept = nullptr;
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
// `S::place_at`, or null.
template <class S>
constexpr auto place_of() noexcept -> frame_place (*)(std::uintptr_t, std::span<char>) noexcept {
  if constexpr (requires(std::uintptr_t pc, std::span<char> out) {
                  { S::place_at(pc, out) } noexcept -> std::same_as<frame_place>;
                })
    return &S::place_at;
  else
    return nullptr;
}
// The default page (src/error_page.cpp): writes it into `rs`.
void write_error_page(const http::request_head& head, const std::exception* thrown,
                      http::response& rs, const page_symbols& symbols) noexcept;
} // namespace detail

// The default error handler: the standard 500 page (the header comment). Its body is
// bounded: each trace has at most throw_trace::max_frames lines, each line is cut at a fixed
// length, and at most three causes are shown. A page longer than the response buffer goes
// on into further buffers (http::response::write); when none is left for a piece (out of
// memory), the page is replaced by its title and a line saying it was left out, never sent
// with pieces missing.
template <symbol_source Symbols = no_symbols>
struct basic_error_page {
  void answer_failure(const http::request_head& head, const std::exception* thrown,
                      http::response& rs) noexcept {
    static constexpr detail::page_symbols symbols{.function_at = &Symbols::function_at,
                                                  .type_name = &Symbols::type_name,
                                                  .image = detail::image_of<Symbols>(),
                                                  .origin_at = detail::origin_of<Symbols>(),
                                                  .place_at = detail::place_of<Symbols>()};
    detail::write_error_page(head, thrown, rs, symbols);
  }
};

} // namespace vtr::web
