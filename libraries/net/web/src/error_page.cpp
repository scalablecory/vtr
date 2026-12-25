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
// The causes the page names at most below its exception. An image can hold a longer nest:
// the memory of its exceptions grows (vtr/cxxabi/runtime.hpp).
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

  // One copy of it: the page is all calls of this, and rare enough to pay for each.
  [[gnu::noinline]] void raw(std::string_view s) noexcept {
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
  // `s` as `text` writes it, in HTML what stands out in its line.
  void strong(std::string_view s) noexcept {
    raw(html ? "<b>" : "");
    text(s);
    raw(html ? "</b>" : "");
  }
  // A line of the page is what is written between the two; in HTML a block of its own, so
  // that a copied page has the same lines.
  void begin() noexcept { raw(html ? "<div>" : ""); }
  void end() noexcept { raw(html ? "</div>\n" : "\n"); }
  void line(std::string_view label, std::string_view value = {}) noexcept {
    begin();
    raw(label);
    text(value);
    end();
  }
  // The line naming an exception; in HTML a heading, the first exception's the page's.
  void heading(bool first, std::string_view name) noexcept {
    if (html)
      raw(first ? "<h1><small>" : "<h2><small>");
    raw(first ? "exception: " : "caused by: ");
    if (html)
      raw("</small>");
    text(name);
    raw(!html ? "\n" : first ? "</h1>\n" : "</h2>\n");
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

// The page's style: the reader's own fonts, light or dark as their system is. What was
// thrown and what it says are large; the lines below are small and muted, but for the
// functions' names. The frames of a closed fold are laid out without height, not left out,
// so that selecting the page copies them too (a browser that has no ::details-content
// leaves them out).
constexpr std::string_view style =
    "<style>"
    ":root{color-scheme:light dark;background:Canvas;--soft:light-dark(#59626e,#a0a9b4)}"
    "body{max-width:60rem;margin:auto;padding:2rem 1.25rem;"
    "font:1rem/1.5 system-ui,sans-serif;overflow-wrap:anywhere}"
    "h1,h2,div,summary{font-family:ui-monospace,Consolas,Menlo,monospace}"
    "h1,h2{margin:1.5rem 0 0;font-size:1.75rem;line-height:1.25;"
    "color:light-dark(#b3261e,#ff9d94)}"
    "h2{margin-top:2rem;border-top:1px solid #8886;padding-top:1.5rem;font-size:1.25rem}"
    "small{font:1rem system-ui,sans-serif;color:var(--soft)}"
    "p{margin:.25rem 0 1rem;font-size:1.125rem}"
    "div,summary{font-size:.8125rem;line-height:1.7;color:var(--soft)}"
    "div{white-space:pre-wrap;padding-left:4ch;text-indent:-4ch}"
    "summary{cursor:pointer;padding-left:2ch}"
    "b{font-weight:400;color:CanvasText}"
    ".app{background:#8882}.app b{font-weight:700}"
    "::details-content{content-visibility:visible;height:0;overflow:hidden}"
    "[open]::details-content{height:auto}"
    "</style>";

// Whose code the frame at return address `pc` is, by the source's `origin_at`.
frame_origin origin(const page_symbols& symbols, std::uintptr_t pc) noexcept {
  return symbols.origin_at == nullptr ? frame_origin::unclassed : symbols.origin_at(pc);
}

// Whether the source classes any of the record's frames: only then does the page mark
// them. An awaited frame is looked up at its destroy function's start + 1, as for its name.
bool classed(const throw_trace::record& trace, const page_symbols& symbols) noexcept {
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

// The lines of `frames`, numbered from `first`: return addresses, or with `awaited` the
// destroy functions of the coroutines the exception left (each a function's start: looked
// up at the byte after it, since `symbols` takes return addresses). On a `marked` page the
// application's frames have a "*", and so has one of the platform's into which a function of
// the application's is inlined: that function is named first. In HTML they stand out, and two
// or more of the platform's in a row are folded under a line saying how many.
void write_frames(page& p, std::span<const std::uintptr_t> frames, std::size_t first, bool awaited,
                  const page_symbols& symbols, bool marked) noexcept {
  char name[line_room];
  char digits[24];
  const auto place_of = [&](std::size_t i) {
    return marked && symbols.place_at != nullptr
               ? symbols.place_at(frames[i] + awaited, std::span<char>(name))
               : frame_place{};
  };
  const auto platform = [&](std::size_t i) {
    return marked && origin(symbols, frames[i] + awaited) != frame_origin::application &&
           place_of(i).inlined.empty();
  };
  std::size_t fold_end = 0; // the index after the open fold's last frame; 0: none is open
  for (std::size_t i = 0; i < frames.size(); ++i) {
    const bool theirs = platform(i);
    if (p.html && theirs && fold_end == 0) {
      std::size_t end = i + 1;
      while (end < frames.size() && platform(end))
        ++end;
      if (end - i > 1) {
        fold_end = end;
        p.raw("<details><summary>");
        p.raw(number(end - i, 10, digits));
        p.raw(awaited ? " awaited platform frames</summary>\n" : " platform frames</summary>\n");
      }
    }
    const bool mine = marked && !theirs;
    if (mine && p.html)
      p.raw("<div class=\"app\">");
    else
      p.begin();
    p.raw("  #");
    p.raw(number(first + i, 10, digits));
    p.raw(mine ? " * " : " ");
    p.raw(number(frames[i], 16, digits));
    frame_place place = mine ? place_of(i) : frame_place{};
    const bool inlined = !place.inlined.empty();
    if (inlined) {
      p.raw(" ");
      p.strong(place.inlined);
      p.raw(" at ");
      p.strong(place.at);
      p.raw(", inlined into");
      place = {}; // written, so its room in `name` is free
    }
    std::uintptr_t offset = 0;
    std::string_view fn = symbols.function_at(
        frames[i] + awaited, std::span<char>(name).subspan(place.at.size()), offset);
    if (awaited)
      fn = coroutine_name(fn);
    if (!fn.empty()) {
      p.raw(" ");
      if (theirs || inlined)
        p.text(fn);
      else
        p.strong(fn);
    }
    if (awaited)
      p.raw(" (awaited)");
    else if (!fn.empty() && place.at.empty()) {
      p.raw("+");
      p.raw(number(offset, 16, digits));
    }
    if (!place.at.empty()) {
      p.raw(awaited ? ", begins at " : " at "); // where it waits is not known
      p.strong(place.at);
    }
    p.end();
    if (i + 1 == fold_end) {
      p.raw("</details>\n");
      fold_end = 0;
    }
  }
}

// The line saying that `count` frames are those of the trace above; none for 0.
void write_shared(page& p, std::size_t count, std::string_view what) noexcept {
  if (count == 0)
    return;
  char digits[24];
  p.begin();
  p.raw("  (");
  p.raw(number(count, 10, digits));
  p.raw(what);
  p.end();
}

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
                 const page_symbols& symbols, bool marked) noexcept {
  if (trace == nullptr) {
    p.line("trace: none (never thrown, or its record overwritten)");
    return;
  }
  p.line("trace (the throw first):");
  const std::uint8_t shared =
      above == nullptr ? 0 : shared_tail(trace->frames, trace->count, above->frames, above->count);
  const std::uint8_t shared_awaited =
      above == nullptr
          ? 0
          : shared_tail(trace->awaiters, trace->awaited, above->awaiters, above->awaited);
  write_frames(p, std::span(trace->frames).first(std::size_t{trace->count} - shared), 0, false,
               symbols, marked);
  write_shared(p, shared, " frames as above)");
  if (trace->truncated)
    p.line("  (deeper frames not kept)");
  // The awaited part: each coroutine the exception left, outward.
  write_frames(p, std::span(trace->awaiters).first(std::size_t{trace->awaited} - shared_awaited),
               trace->count, true, symbols, marked);
  write_shared(p, shared_awaited, " awaited frames as above)");
  if (trace->awaited_truncated)
    p.line("  (outer awaiting coroutines not kept)");
}

// The line naming the program's build, for a source that has one; before every frame, since
// tools/symbolize/symbolize.py reads the page from the top.
void write_image(page& p, const page_symbols& symbols) noexcept {
  if (symbols.image == nullptr)
    return;
  char image[line_room];
  p.line("image: ", symbols.image(std::span<char>(image)));
}

// The lines naming one exception: its type (for a nest, the class std::throw_with_nested
// was given, not the runtime's nest type), its code and domain (a vtr::failure), its
// what(), which HTML shows large under the type; in text the image line after the first's
// (HTML has it under the request).
void write_exception(page& p, const std::exception& thrown, const page_symbols& symbols,
                     bool first) noexcept {
  const std::type_info& type = throw_trace::made_around(thrown);
  std::string_view name = kind_name(type);
  char readable[line_room];
  if (name.empty())
    name = symbols.type_name(type.name(), std::span<char>(readable));
  p.heading(first, name);
  if (p.html) {
    p.raw("<p>");
    p.text(thrown.what());
    p.raw("</p>\n");
  }
  if (const auto* f = dynamic_cast<const failure*>(&thrown)) {
    p.line("code: ", errc_name(f->code()));
    if (f->domain() != nullptr) {
      char digits[24];
      p.begin();
      p.raw("domain: ");
      p.text(f->domain()->name);
      p.raw(" (detail ");
      p.raw(number(f->detail(), 10, digits));
      p.raw(")");
      p.end();
    }
  }
  if (!p.html)
    p.line("what: ", thrown.what());
  if (first && !p.html)
    write_image(p, symbols);
}

} // namespace

void write_error_page(const http::request_head& head, const std::exception* thrown,
                      http::response& rs, const page_symbols& symbols) noexcept {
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
    out.raw("</title><meta name=\"viewport\" content=\"width=device-width\">");
    out.raw(style);
    out.raw("</head>\n<body><strong>");
    out.raw(title);
    out.raw("</strong>\n");
  } else {
    rs.content_type = "text/plain; charset=utf-8";
    out.raw(title);
    out.raw("\n\n");
  }
  out.begin();
  out.raw("request: ");
  out.text(head.method);
  out.raw(" ");
  out.text(head.target);
  out.end();
  if (thrown == nullptr)
    out.heading(true, "a type not derived from std::exception");
  else if (out.html)
    write_image(out, symbols);
  std::optional<throw_trace::record> above;
  for (std::size_t i = 0; i < count; ++i) {
    write_exception(out, *levels[i], symbols, i == 0);
    const auto trace = throw_trace::find(*levels[i]);
    write_trace(out, trace ? &*trace : nullptr, above ? &*above : nullptr, symbols, marked);
    above = trace;
  }
  if (foreign_cause)
    out.heading(false, "a type not derived from std::exception");
  if (more_causes)
    out.line("(more causes not shown)");
  if (marked)
    out.line("  (* the application's frames; the others are the platform's)");
  if (out.html)
    out.raw("</body></html>\n");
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
