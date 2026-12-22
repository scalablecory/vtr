// The default error page (errors.hpp): the standard 500 page, HTML or plain text, with the
// exception's information and the stack trace of its throw. Linked only by a program that
// names basic_error_page; its call to throw_trace::find needs the program linked with the
// capture (vtr::throw-trace-capture, decision 0105), or the link fails.
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <typeinfo>
#include <vtr/core/failure.hpp>
#include <vtr/throw_trace/causes.hpp>
#include <vtr/throw_trace/trace.hpp>
#include <vtr/web/errors.hpp>
#include <vtr/web/negotiate.hpp>

namespace vtr::web::detail {
namespace {

constexpr std::string_view title = "500 Internal Server Error";
// The causes the page names at most below its exception. An image's exception pool holds
// a nest of at most three while the page walks it (vtr/throw_trace/causes.hpp).
constexpr std::size_t max_causes = 3;
// One line's longest text before escaping, and its longest escaped (6 bytes per '"').
constexpr std::size_t line_room = 160;

// The readable name of a vtr kind, or empty for another type.
std::string_view kind_name(const std::type_info& type) noexcept {
  if (type == typeid(io_failure))
    return "vtr::io_failure";
  if (type == typeid(connection_failure))
    return "vtr::connection_failure";
  if (type == typeid(protocol_failure))
    return "vtr::protocol_failure";
  if (type == typeid(malformed_data))
    return "vtr::malformed_data";
  if (type == typeid(authentication_failure))
    return "vtr::authentication_failure";
  if (type == typeid(state_conflict))
    return "vtr::state_conflict";
  if (type == typeid(invalid_argument))
    return "vtr::invalid_argument";
  if (type == typeid(out_of_space))
    return "vtr::out_of_space";
  return {};
}

// The page being written into the response, escaped for HTML when `html`. A piece the
// response refuses (no buffer left: response::write is all or nothing) sets `cut`, and
// nothing more is written: write_error_page then replaces the page (errors.hpp).
struct page {
  http::response& rs;
  bool html;
  bool cut = false;

  void raw(std::string_view s) noexcept {
    if (!cut && !rs.write(s))
      cut = true;
  }
  // `s` cut at line_room bytes, escaped when html (RFC: the five characters HTML 5 reserves).
  void text(std::string_view s) noexcept {
    if (s.size() > line_room)
      s = s.substr(0, line_room);
    if (!html) {
      raw(s);
      return;
    }
    std::size_t from = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
      std::string_view entity;
      switch (s[i]) {
      case '&':
        entity = "&amp;";
        break;
      case '<':
        entity = "&lt;";
        break;
      case '>':
        entity = "&gt;";
        break;
      case '"':
        entity = "&quot;";
        break;
      case '\'':
        entity = "&#39;";
        break;
      default:
        continue;
      }
      raw(s.substr(from, i - from));
      raw(entity);
      from = i + 1;
    }
    raw(s.substr(from));
  }
  void line(std::string_view label, std::string_view value) noexcept {
    raw(label);
    text(value);
    raw("\n");
  }
};

// `value` in base 16 (with "0x") or 10 into `out`; the digits written. (No printf: an
// image has none.)
std::string_view number(std::uintmax_t value, unsigned base, std::span<char, 24> out) noexcept {
  constexpr char digits[] = "0123456789abcdef";
  std::size_t at = out.size();
  do {
    out[--at] = digits[value % base];
    value /= base;
  } while (value != 0);
  if (base == 16) {
    out[--at] = 'x';
    out[--at] = '0';
  }
  return {out.data() + at, out.size() - at};
}

// Whether the request prefers HTML: unless its Accept rates text/plain above text/html,
// or refuses text/html (q=0). Without Accept, HTML.
bool wants_html(const http::request_head& head) noexcept {
  const std::string_view accept = head.find("accept");
  if (accept.empty())
    return true;
  static constexpr std::string_view types[] = {"text/html", "text/plain"};
  accept_match rated[2]{}; // one pass over the value for both
  match_accepts(accept, types, rated);
  const accept_match as_html = rated[0], as_text = rated[1];
  if (as_html.specificity != 0 && as_html.value == 0)
    return false;
  return as_html.value >= as_text.value;
}

// A coroutine's name without the clone suffix its destroy function's symbol carries
// (GCC's demangler: " [clone .destroy]"; LLVM's: " (.destroy)"), so it reads as the
// coroutine's own.
std::string_view coroutine_name(std::string_view name) noexcept {
  for (const std::string_view suffix :
       {std::string_view{" [clone .destroy]"}, std::string_view{" [clone .cleanup]"},
        std::string_view{" (.destroy)"}, std::string_view{" (.cleanup)"}}) {
    if (name.ends_with(suffix))
      return name.substr(0, name.size() - suffix.size());
  }
  return name;
}

// The style of a classed page's frames: the application's stand out, the platform's are
// muted.
constexpr std::string_view frame_style =
    "<style>.platform{color:#707070}"
    ".app{color:#000;background:#fff0a8;font-weight:bold}</style>";

// Whose code the frame at return address `pc` is, by the source's `origin_at`.
frame_origin origin(page_symbols symbols, std::uintptr_t pc) noexcept {
  return symbols.origin_at == nullptr ? frame_origin::unclassed : symbols.origin_at(pc);
}

// Whether the source classes any of the record's frames: only then does the page mark
// them. An awaited frame is looked up at its destroy function's start + 1, as for its name.
bool classed(const throw_trace::record& trace, page_symbols symbols) noexcept {
  for (std::uint8_t i = 0; i < trace.count; ++i) {
    if (origin(symbols, trace.frames[i]) != frame_origin::unclassed)
      return true;
  }
  for (std::uint8_t i = 0; i < trace.awaited; ++i) {
    if (origin(symbols, trace.awaiters[i] + 1) != frame_origin::unclassed)
      return true;
  }
  return false;
}

// A frame line's start: "  #<number> ", and on a classed page "* " for an application's
// frame, inside a shaded span in HTML.
void frame_start(page& p, std::size_t index, bool mine, std::span<char, 24> digits) noexcept {
  if (mine && p.html)
    p.raw("<span class=\"app\">");
  p.raw("  #");
  p.raw(number(index, 10, digits));
  p.raw(mine ? " * " : " ");
}

// A frame line's end: its newline, and the span an application's frame opened.
void frame_end(page& p, bool mine) noexcept { p.raw(mine && p.html ? "</span>\n" : "\n"); }

// How many frames at the outer end of `inner` (the innermost first) are, in order, a run
// of `outer`'s frames too, keeping `inner`'s first: the longest such tail. A record cut at
// max_frames lost its outermost frames, so the run need not end where `outer` ends; it
// must reach `inner`'s end, or what follows it was not above.
std::uint8_t shared_tail(const std::uintptr_t* inner, std::uint8_t inner_count,
                         const std::uintptr_t* outer, std::uint8_t outer_count) noexcept {
  for (std::uint8_t from = 1; from < inner_count; ++from) {
    for (std::uint8_t at = 0; at < outer_count; ++at) {
      std::uint8_t run = 0;
      while (from + run < inner_count && at + run < outer_count &&
             inner[from + run] == outer[at + run])
        ++run;
      if (run != 0 && from + run == inner_count)
        return run;
    }
  }
  return 0;
}

// `trace`'s frames, its machine frames then its awaited ones; with `above` (the trace of
// the exception this one caused, printed before it), the outer frames both share are one
// line saying how many.
void write_trace(page& p, const throw_trace::record* trace, const throw_trace::record* above,
                 page_symbols symbols, bool marked) noexcept {
  if (trace == nullptr) {
    p.raw("trace: none (never thrown, or its record overwritten)\n");
    return;
  }
  p.raw("trace (the throw first):\n");
  if (marked && p.html)
    p.raw("<span class=\"platform\">");
  char name[line_room];
  char digits[24];
  const std::uint8_t shared =
      above == nullptr ? 0 : shared_tail(trace->frames, trace->count, above->frames, above->count);
  const std::uint8_t shared_awaited =
      above == nullptr
          ? 0
          : shared_tail(trace->awaiters, trace->awaited, above->awaiters, above->awaited);
  for (std::uint8_t i = 0; i + shared < trace->count; ++i) {
    const std::uintptr_t pc = trace->frames[i];
    const bool mine = marked && origin(symbols, pc) == frame_origin::application;
    frame_start(p, i, mine, digits);
    p.raw(number(pc, 16, digits));
    std::uintptr_t offset = 0;
    const std::string_view fn = symbols.function_at(pc, std::span<char>(name), offset);
    if (!fn.empty()) {
      p.raw(" ");
      p.text(fn);
      p.raw("+");
      p.raw(number(offset, 16, digits));
    }
    frame_end(p, mine);
  }
  if (shared != 0) {
    p.raw("  (");
    p.raw(number(shared, 10, digits));
    p.raw(" frames as above)\n");
  }
  if (trace->truncated)
    p.raw("  (deeper frames not kept)\n");
  // The awaited part: each coroutine the exception left, outward, by its destroy function
  // (a function's start: looked up at itself, not at the byte before as a return address).
  for (std::uint8_t i = 0; i + shared_awaited < trace->awaited; ++i) {
    const std::uintptr_t fn_start = trace->awaiters[i];
    const bool mine = marked && origin(symbols, fn_start + 1) == frame_origin::application;
    frame_start(p, std::size_t{trace->count} + i, mine, digits);
    p.raw(number(fn_start, 16, digits));
    std::uintptr_t offset = 0;
    const std::string_view fn =
        coroutine_name(symbols.function_at(fn_start + 1, std::span<char>(name), offset));
    if (!fn.empty()) {
      p.raw(" ");
      p.text(fn);
    }
    p.raw(" (awaited)");
    frame_end(p, mine);
  }
  if (shared_awaited != 0) {
    p.raw("  (");
    p.raw(number(shared_awaited, 10, digits));
    p.raw(" awaited frames as above)\n");
  }
  if (trace->awaited_truncated)
    p.raw("  (outer awaiting coroutines not kept)\n");
  if (marked && p.html)
    p.raw("</span>");
}

// The lines naming one exception: its type after `label` (for a nest, the class
// std::throw_with_nested was given, not the runtime's nest type), its code and domain (a
// vtr::failure), its what(); and the image line after the first's.
void write_exception(page& p, std::string_view label, const std::exception& thrown,
                     page_symbols symbols, bool first) noexcept {
  const std::type_info& type = throw_trace::made_around(thrown);
  std::string_view name = kind_name(type);
  char readable[line_room];
  if (name.empty())
    name = symbols.type_name(type.name(), std::span<char>(readable));
  p.line(label, name);
  if (const auto* f = dynamic_cast<const failure*>(&thrown)) {
    p.line("code: ", errc_name(f->code()));
    if (f->domain() != nullptr) {
      char digits[24];
      p.raw("domain: ");
      p.text(f->domain()->name);
      p.raw(" (detail ");
      p.raw(number(f->detail(), 10, digits));
      p.raw(")\n");
    }
  }
  p.line("what: ", thrown.what());
  if (first && symbols.image != nullptr) {
    char image[line_room];
    p.line("image: ", symbols.image(std::span<char>(image)));
  }
}

} // namespace

void write_error_page(const http::request_head& head, const std::exception* thrown,
                      http::response& rs, page_symbols symbols) noexcept {
  page out{rs, wants_html(head)};
  rs.status = 500;
  // The exception, then each cause inward (std::throw_with_nested's nest), up to max_causes.
  const std::exception* levels[1 + max_causes] = {thrown};
  std::size_t count = thrown == nullptr ? 0 : 1;
  bool foreign_cause = false; // the innermost named level's cause is not a std::exception
  bool more_causes = false;   // a cause past max_causes was left out
  while (count != 0) {
    const throw_trace::cause next = throw_trace::cause_of(*levels[count - 1]);
    if (!next.nested)
      break;
    if (next.exception == nullptr) {
      foreign_cause = true;
      break;
    }
    if (count == 1 + max_causes) {
      more_causes = true;
      break;
    }
    levels[count++] = next.exception;
  }
  bool marked = false;
  for (std::size_t i = 0; i < count && !marked; ++i) {
    const auto trace = throw_trace::find(*levels[i]);
    marked = trace && classed(*trace, symbols);
  }
  if (out.html) {
    rs.content_type = "text/html; charset=utf-8";
    out.raw("<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>");
    out.raw(title);
    out.raw("</title>");
    if (marked)
      out.raw(frame_style);
    out.raw("</head>\n<body><h1>");
    out.raw(title);
    out.raw("</h1>\n<pre>");
  } else {
    rs.content_type = "text/plain; charset=utf-8";
    out.raw(title);
    out.raw("\n\n");
  }
  out.raw("request: ");
  out.text(head.method);
  out.raw(" ");
  out.line("", head.target);
  if (thrown == nullptr)
    out.raw("exception: a type not derived from std::exception\n");
  std::optional<throw_trace::record> above;
  for (std::size_t i = 0; i < count; ++i) {
    write_exception(out, i == 0 ? "exception: " : "caused by: ", *levels[i], symbols, i == 0);
    const auto trace = throw_trace::find(*levels[i]);
    write_trace(out, trace ? &*trace : nullptr, above ? &*above : nullptr, symbols, marked);
    above = trace;
  }
  if (foreign_cause)
    out.raw("caused by: a type not derived from std::exception\n");
  if (more_causes)
    out.raw("(more causes not shown)\n");
  if (marked)
    out.raw("  (* the application's frames; the others are the platform's)\n");
  if (out.html)
    out.raw("</pre></body></html>\n");
  if (out.cut) {
    // Out of memory part way: the title and why, in plain text, which the response buffer
    // holds (it held the page's start).
    rs.clear_body();
    rs.content_type = "text/plain; charset=utf-8";
    (void)rs.write(title);
    (void)rs.write("\n\n(the page was left out: no memory for it)\n");
  }
}

} // namespace vtr::web::detail
