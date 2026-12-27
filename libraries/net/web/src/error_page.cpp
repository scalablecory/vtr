// The default error page (errors.hpp): the standard 500 page, HTML or plain text, with the
// exception's information and the stack trace of its throw. Linked only by a program that
// names basic_error_page; its call to throw_trace::find needs the program linked with the
// capture (vtr::throw-trace-capture, decision 0105), or the link fails.
#include <algorithm>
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
constexpr std::string_view foreign_type = "a type not derived from std::exception";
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

// The page being written into the response. A piece the response refuses (no buffer left:
// response::write is all or nothing) sets `cut`, and nothing more is written:
// write_error_page then replaces the page (errors.hpp).
struct page {
  http::response& rs;
  bool html;   // the answer is HTML, so every text is escaped
  bool markup; // what is being written is laid out as HTML; else it is the plain text
  bool cut = false;

  // One copy of it: the page is all calls of this, and rare enough to pay for each.
  [[gnu::noinline]] void raw(std::string_view s) noexcept {
    if (!cut && !s.empty() && !rs.write(s))
      cut = true;
  }
  // `s` cut at line_room bytes, escaped when html (RFC: the five characters HTML 5 reserves).
  [[gnu::noinline]] void text(std::string_view s) noexcept {
    if (s.size() > line_room)
      s = s.substr(0, line_room);
    std::size_t from = 0;
    for (std::size_t i = 0; html && i < s.size(); ++i) {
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
  // `s` as `text` writes it, in the layout what stands out in its line: a name or a place.
  [[gnu::noinline]] void strong(std::string_view s) noexcept {
    raw(markup ? "<b>" : "");
    text(s);
    raw(markup ? "</b>" : "");
  }
  // What is written between the two is a line of the page.
  void begin() noexcept { raw(markup ? "<p>" : ""); }
  void end() noexcept { raw(markup ? "</p>\n" : "\n"); }
  [[gnu::noinline]] void line(std::string_view label, std::string_view value = {}) noexcept {
    begin();
    raw(label);
    text(value);
    end();
  }
  // `value` in base 16 (with "0x") or 10. (No printf: an image has none.)
  [[gnu::noinline]] void number(std::uintmax_t value, unsigned base = 10) noexcept {
    char digits[24];
    std::size_t at = sizeof digits;
    do {
      digits[--at] = "0123456789abcdef"[value % base];
      value /= base;
    } while (value != 0);
    if (base == 16) {
      digits[--at] = 'x';
      digits[--at] = '0';
    }
    raw({digits + at, sizeof digits - at});
  }
};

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

// The layout's style: the reader's own fonts, light or dark as their system is. What
// happened is large, the application's calls are shaded (on paper too) and the platform's
// muted. The headings are one level, the first apart: a screen reader's list of them is what
// happened, what it was thrown while handling, and the calls (`.led`) of each. The plain
// text at the end (`.raw`) is laid out without height while it is closed, not left out, so
// that selecting the page copies it too (a browser that has no ::details-content leaves it
// out); the other folds are left to the browser.
constexpr std::string_view style =
    "<style>"
    ":root{color-scheme:light dark;background:Canvas;--soft:light-dark(#59626e,#a0a9b4);"
    "--loud:light-dark(#b3261e,#ff9d94)}"
    "body{max-width:52rem;margin:auto;padding:2rem 1.25rem;"
    "font:1rem/1.5 system-ui,sans-serif;overflow-wrap:anywhere}"
    "p,h1,h2{margin:0}"
    "h1,h2{line-height:1.25;color:var(--loud)}"
    "h1{margin-top:1.5rem;font-size:1.875rem}"
    "h2{font-size:1.375rem}"
    ".led{margin:2.5rem 0 .5rem;font-size:1rem;font-weight:400;color:inherit}"
    "section{margin:1rem 0 0 .25rem;padding-left:1.25rem;border-left:3px solid var(--loud)}"
    "i,summary,pre,.by{color:var(--soft);font-style:normal}"
    "b,div,summary,pre{font-family:ui-monospace,Consolas,Menlo,monospace;font-size:.875rem}"
    "div,summary,.by{padding:.25rem .75rem}"
    ".app{background:#8882;print-color-adjust:exact}"
    "summary{cursor:pointer}"
    "pre{margin:0;padding-left:2.25rem;white-space:pre-wrap}"
    ".raw{margin-top:2.5rem}"
    ".raw::details-content{content-visibility:visible;height:0;overflow:hidden}"
    ".raw[open]::details-content{height:auto}";
// And of the source lines, in a program that has them.
constexpr std::string_view code_style =
    "code{display:block;color:var(--soft);font:.875rem/1.5 ui-monospace,Consolas,Menlo,monospace}";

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

// Frames of a trace, all return addresses, or all `awaited`: the destroy functions of the
// coroutines the exception left, each a function's start and looked up at the byte after it,
// since the symbols take return addresses. With the full tier (VTR_ASYNC_FRAMES) a waiting
// coroutine's is instead the byte before the return address of the call it waits in, so the
// byte after it is that return address (write_name).
struct frame_list {
  std::span<const std::uintptr_t> at;
  bool awaited;
};

// How the page names frames, and whether it marks the application's.
struct naming {
  const page_symbols& symbols;
  bool marked;

  // The name, into `out`, of the application's function inlined at the call that returns to
  // `pc`, the innermost at `level` 0; empty past the last. A frame is then more than one call
  // to a reader: these, and the function that holds them.
  [[nodiscard]] std::string_view inlined(std::uintptr_t pc, std::uint32_t level,
                                         std::span<char> out) const noexcept {
    return marked && symbols.inlined_at != nullptr ? symbols.inlined_at(pc, level, out)
                                                   : std::string_view();
  }
  [[nodiscard, gnu::noinline]] bool has_inlined(std::uintptr_t pc,
                                                std::uint32_t level) const noexcept {
    char room[line_room];
    return !inlined(pc, level, std::span<char>(room)).empty();
  }
  [[nodiscard]] std::string_view place(std::uintptr_t pc, std::uint32_t level,
                                       std::span<char> out) const noexcept {
    return symbols.place_at != nullptr ? symbols.place_at(pc, level, out) : std::string_view();
  }
  // Whether the function that holds `pc` is the application's.
  [[nodiscard]] bool holds(std::uintptr_t pc) const noexcept {
    return marked && origin(symbols, pc) == frame_origin::application;
  }
  // Whether the frame has anything of the application's.
  [[nodiscard]] bool application(std::uintptr_t pc) const noexcept {
    return holds(pc) || has_inlined(pc, 0);
  }
  // The name of the function holding `pc`, into `out`, and pc's offset in it.
  std::string_view function(std::uintptr_t pc, bool awaited, std::span<char> out,
                            std::uintptr_t& offset) const noexcept {
    const std::string_view name = symbols.function_at(pc, out, offset);
    return awaited ? coroutine_name(name) : name;
  }
};

// The same, and the application's source lines when `Source` and `lines`. What writes a
// frame is a template over `Source`, so that a program without the lines has nothing of them.
template <bool Source>
struct sourced : naming {
  bool lines;

  [[nodiscard]] std::string_view line(std::uintptr_t pc, std::uint32_t level) const noexcept {
    return lines && symbols.source_at != nullptr ? symbols.source_at(pc, level)
                                                 : std::string_view();
  }
};

// The name of a call and, for one of the application's, its place: at `level` one of the
// functions inlined in the frame, or the one that holds them; true when there is another
// around it. The layout leaves out the offset, which only the plain text needs.
template <bool Source>
[[gnu::noinline]] bool write_name(page& p, std::uintptr_t frame, bool awaited, std::uint32_t level,
                                  const sourced<Source>& names) noexcept {
  char buffer[line_room];
  const std::span<char> room(buffer);
  const std::uintptr_t pc = frame + (awaited ? 1 : 0);
  std::uintptr_t offset = 0;
  std::string_view fn = names.inlined(pc, level, room);
  const bool inlined = !fn.empty();
  const bool mine = inlined || names.holds(pc);
  if (!inlined)
    fn = names.function(pc, awaited, room, offset);
  if (fn.empty() && p.markup)
    p.number(frame, 16);
  else if (mine)
    p.strong(fn);
  else
    p.text(fn);
#if VTR_ASYNC_FRAMES
  // With the full tier (decision 0107 item 5) a waiting coroutine's frame is the place in its
  // function where it waits; the running one's, and one whose waiter recorded no place, is
  // still its function's start, one byte before `pc`.
  std::uintptr_t into = 1;
  if (awaited) {
    char other[line_room];
    (void)names.symbols.function_at(pc, std::span<char>(other), into);
  }
  const bool waits = into != 1;
#else
  constexpr bool waits = false; // every awaited frame is a function's start
#endif
  // The name is written: its room is free for the place.
  const std::string_view place = mine ? names.place(pc, level, room) : std::string_view();
  if (!place.empty()) {
    p.raw(waits ? ", waiting at " : awaited ? ", which begins at " : " at ");
    p.strong(place);
  } else if (!awaited && !p.markup && !fn.empty()) {
    p.raw("+");
    p.number(offset, 16);
  }
#if VTR_ASYNC_FRAMES
  // The plain text marks an awaited frame on its first line, which tools/symbolize reads,
  // before the source line that a waiting one has.
  if (awaited && level == 0 && !p.markup)
    p.raw(" (awaited)");
#endif
  if constexpr (Source) {
    const std::string_view line =
        mine && (!awaited || waits) ? names.line(pc, level) : std::string_view();
    if (!line.empty()) {
      p.raw(p.markup ? "<code>" : "\n       ");
      p.text(line);
      p.raw(p.markup ? "</code>" : "");
    }
  }
  return inlined;
}

// The plain text's lines of `frames`, numbered from `first`, with their addresses; the
// application's are marked with a "*".
template <bool Source>
[[gnu::noinline]] void write_frames(page& p, frame_list frames, std::size_t first,
                                    const sourced<Source>& names) noexcept {
  for (std::size_t i = 0; i < frames.at.size(); ++i) {
    const bool mine = names.application(frames.at[i] + (frames.awaited ? 1 : 0));
    p.raw("  #");
    p.number(first + i);
    p.raw(mine ? " * " : " ");
    p.number(frames.at[i], 16);
    p.raw(" ");
    for (std::uint32_t level = 0; write_name(p, frames.at[i], frames.awaited, level, names);
         ++level)
      p.raw("\n       inlined into ");
#if VTR_ASYNC_FRAMES
    p.raw("\n"); // write_name marked an awaited frame
#else
    // The word that tools/symbolize/symbolize.py knows a destroy function by.
    p.raw(frames.awaited ? " (awaited)\n" : "\n");
#endif
  }
}

// The layout's lines of `frames`: a block for each of the application's calls, inlined or not
// (for each frame, when the page marks none), and one fold for the platform's in a row.
template <bool Source>
[[gnu::noinline]] void write_blocks(page& p, frame_list frames,
                                    const sourced<Source>& names) noexcept {
  const std::uintptr_t past = frames.awaited ? 1 : 0;
  for (std::size_t i = 0; i < frames.at.size();) {
    std::uint32_t level = 0;
    bool more = true;
    while (more && (!names.marked || names.holds(frames.at[i] + past) ||
                    names.has_inlined(frames.at[i] + past, level))) {
      p.raw(names.marked ? "<div class=\"app\">" : "<div>");
      more = write_name(p, frames.at[i], frames.awaited, level++, names);
      p.raw("</div>\n");
    }
    if (!more) {
      ++i;
      continue;
    }
    // The function that holds them is the platform's.
    std::size_t end = i + 1;
    while (end < frames.at.size() && !names.application(frames.at[end] + past))
      ++end;
    p.raw("<details><summary>");
    p.number(end - i);
    p.raw(frames.awaited ? " platform coroutine" : " platform call");
    p.raw(end - i == 1 ? "</summary><pre>" : "s</summary><pre>");
    for (; i < end; ++i, level = 0) {
      write_name(p, frames.at[i], frames.awaited, level, names);
      p.raw("\n");
    }
    p.raw("</pre></details>\n");
  }
}

// How many frames at the outer end of `inner` (the innermost first) are, in order, a run
// of `outer`'s frames too, keeping `inner`'s first: the longest such tail. A record cut at
// max_frames lost its outermost frames, so the run need not end where `outer` ends; it
// must reach `inner`'s end, or what follows it was not above.
std::size_t shared_tail(std::span<const std::uintptr_t> inner,
                        std::span<const std::uintptr_t> outer) noexcept {
  for (std::size_t from = 1; from < inner.size(); ++from) {
    for (std::size_t at = 0; at < outer.size(); ++at) {
      std::size_t run = 0;
      while (from + run < inner.size() && at + run < outer.size() &&
             inner[from + run] == outer[at + run])
        ++run;
      if (run != 0 && from + run == inner.size())
        return run;
    }
  }
  return 0;
}

// A trace's two lists, and how many frames at the end of each are in the trace written
// before it (`above`, or null), which are not written again.
struct trace_parts {
  std::span<const std::uintptr_t> calls;
  std::span<const std::uintptr_t> coroutines;
  std::size_t shared_calls = 0;
  std::size_t shared_coroutines = 0;

  trace_parts(const throw_trace::record& trace, const throw_trace::record* above) noexcept
      : calls(std::span(trace.frames).first(trace.count)),
        coroutines(std::span(trace.awaiters).first(trace.awaited)) {
    if (above == nullptr)
      return;
    shared_calls = shared_tail(calls, std::span(above->frames).first(above->count));
    shared_coroutines = shared_tail(coroutines, std::span(above->awaiters).first(above->awaited));
  }
};

// The layout's line that a list goes on as the one above does, from the function of `frame`.
void write_as_above(page& p, std::string_view before, std::uintptr_t frame, bool awaited,
                    const naming& names) noexcept {
  char buffer[line_room];
  const std::span<char> room(buffer);
  std::uintptr_t offset = 0;
  p.raw("<p class=\"by\">");
  p.raw(before);
  const std::uintptr_t pc = frame + (awaited ? 1 : 0);
  if (names.marked && !names.application(pc)) { // its name is in a fold above, not in sight
    p.raw("the platform, as above</p>\n");
    return;
  }
  const std::string_view inlined = names.inlined(pc, 0, room);
  p.strong(inlined.empty() ? names.function(pc, awaited, room, offset) : inlined);
  p.raw(", and from there as above</p>\n");
}

// How many of `calls` belong to the running coroutine, `destroy` its destroy function: those
// up to the first with its name. What follows them ran it. 0 when no call has the name.
std::size_t calls_in(std::span<const std::uintptr_t> calls, std::uintptr_t destroy,
                     const naming& names) noexcept {
  char room[line_room];
  char other[line_room];
  std::uintptr_t offset = 0;
  const std::string_view running = names.function(destroy + 1, true, std::span<char>(room), offset);
  for (std::size_t i = 0; i < calls.size() && !running.empty(); ++i) {
    if (names.function(calls[i], false, std::span<char>(other), offset) == running)
      return i + 1;
  }
  return 0;
}

// The layout of a trace, one list of who called whom: the calls up to the running
// coroutine, the coroutines that await it, then the calls that ran them all.
template <bool Source>
void write_calls(page& p, const throw_trace::record& trace, const throw_trace::record* above,
                 const sourced<Source>& names) noexcept {
  const trace_parts parts(trace, above);
  const std::span calls = parts.calls.first(parts.calls.size() - parts.shared_calls);
  const std::size_t running =
      parts.coroutines.empty() ? 0 : calls_in(calls, parts.coroutines[0], names);
  const std::size_t inner = running == 0 ? calls.size() : running;
  write_blocks(p, {calls.first(inner), false}, names);
  // The running coroutine is among the calls; when it was not found there it is named here.
  const std::span waiting = parts.coroutines.subspan(running == 0 ? 0 : 1);
  const std::size_t shown = waiting.size() - std::min(parts.shared_coroutines, waiting.size());
  if (shown != 0) {
    p.raw(running == 0 ? "<p class=\"by\">in coroutines, each awaited by the next</p>\n"
                       : "<p class=\"by\">awaited by</p>\n");
    write_blocks(p, {waiting.first(shown), true}, names);
  }
  if (shown != waiting.size())
    write_as_above(p, "awaited by ", waiting[shown], true, names);
  if (trace.awaited_truncated)
    p.raw("<p class=\"by\">(outer awaiting coroutines not kept)</p>\n");
  if (inner != calls.size()) {
    if (!waiting.empty())
      p.raw("<p class=\"by\">run by</p>\n");
    write_blocks(p, {calls.subspan(inner), false}, names);
  }
  if (parts.shared_calls != 0 && shown == waiting.size())
    write_as_above(p, "", parts.calls[calls.size()], false, names);
  if (trace.truncated)
    p.raw("<p class=\"by\">(deeper frames not kept)</p>\n");
}

// The plain text's line saying that `count` frames are those of the trace above.
void write_shared(page& p, std::size_t count, std::string_view what) noexcept {
  if (count == 0)
    return;
  p.raw("  (from here the same ");
  p.number(count);
  p.raw(what);
}

// The plain text of a trace: its machine frames, then its awaited ones.
template <bool Source>
void write_trace(page& p, const throw_trace::record* trace, const throw_trace::record* above,
                 const sourced<Source>& names) noexcept {
  if (trace == nullptr) {
    p.line("calls: none (never thrown, or its record overwritten)");
    return;
  }
  const trace_parts parts(*trace, above);
  p.raw("calls, the latest first");
  p.raw(names.marked ? " (*: the application's own code):\n" : ":\n");
  write_frames(p, {parts.calls.first(parts.calls.size() - parts.shared_calls), false}, 0, names);
  write_shared(p, parts.shared_calls, " calls as above)\n");
  if (trace->truncated)
    p.line("  (deeper frames not kept)");
  if (!parts.coroutines.empty())
    p.line("its coroutines, the running one first, each awaited by the next:");
  write_frames(p, {parts.coroutines.first(parts.coroutines.size() - parts.shared_coroutines), true},
               parts.calls.size(), names);
  write_shared(p, parts.shared_coroutines, " coroutines as above)\n");
  if (trace->awaited_truncated)
    p.line("  (outer awaiting coroutines not kept)");
}

// An exception's type (for a nest, the class std::throw_with_nested was given, not the
// runtime's nest type), its name into `out`.
[[gnu::noinline]] std::string_view
type_of(const std::exception& thrown, const page_symbols& symbols, std::span<char> out) noexcept {
  const std::type_info& type = throw_trace::made_around(thrown);
  const std::string_view name = kind_name(type);
  return name.empty() ? symbols.type_name(type.name(), out) : name;
}

// The line of a vtr::failure's code and domain; the layout has none when it would only
// repeat what the exception says.
void write_code(page& p, const std::exception& thrown) noexcept {
  const auto* f = dynamic_cast<const failure*>(&thrown);
  if (f == nullptr)
    return;
  const std::string_view code = errc_name(f->code());
  if (p.markup && f->domain() == nullptr && thrown.what() == code)
    return;
  p.line("code: ", code);
  if (f->domain() == nullptr)
    return;
  p.begin();
  p.raw("domain: ");
  p.text(f->domain()->name);
  p.raw(" (detail ");
  p.number(f->detail());
  p.raw(")");
  p.end();
}

// Where an exception was thrown from, for a reader of the application: the innermost of its
// calls in the trace; nothing when there is none.
template <bool Source>
[[gnu::noinline]] void write_from(page& p, const throw_trace::record* trace,
                                  std::string_view before, const sourced<Source>& names) noexcept {
  for (std::size_t i = 0; trace != nullptr && i < trace->count; ++i) {
    if (!names.application(trace->frames[i]))
      continue;
    p.raw(before);
    write_name(p, trace->frames[i], false, 0, names);
    return;
  }
}

// An exception and those it was thrown while handling, the last thrown first.
struct chain {
  const std::exception* levels[1 + max_causes]{};
  std::optional<throw_trace::record> traces[1 + max_causes];
  std::size_t count = 0;
  bool foreign = false; // the innermost level's cause is not a std::exception
  bool more = false;    // a cause past max_causes was left out

  explicit chain(const std::exception* thrown) noexcept {
    for (; thrown != nullptr; ++count) {
      if (count == 1 + max_causes) {
        more = true;
        return;
      }
      levels[count] = thrown;
      traces[count] = throw_trace::find(*thrown);
      const throw_trace::cause next = throw_trace::cause_of(*thrown);
      foreign = next.nested && next.exception == nullptr;
      thrown = next.nested ? next.exception : nullptr;
    }
  }
  [[nodiscard]] const throw_trace::record* trace(std::size_t i) const noexcept {
    return traces[i] ? &*traces[i] : nullptr;
  }
  // Whether level `i` is what started it all.
  [[nodiscard]] bool root(std::size_t i) const noexcept {
    return i + 1 == count && !foreign && !more;
  }
};

// The page as plain text: the exceptions, each with its trace and the addresses that
// tools/symbolize/symbolize.py reads. The image line is before every frame, since that
// reads a page from the top.
template <bool Source>
void write_text(page& p, const http::request_head& head, const chain& thrown,
                const sourced<Source>& names) noexcept {
  char room[line_room];
  p.raw(title);
  p.raw("\n\nrequest: ");
  p.text(head.method);
  p.raw(" ");
  p.text(head.target);
  p.raw("\n");
  if (thrown.count == 0)
    p.line("exception: ", foreign_type);
  for (std::size_t i = 0; i < thrown.count; ++i) {
    const std::exception& level = *thrown.levels[i];
    if (i != 0)
      p.raw(thrown.root(i) ? "\nthrown while handling this, the root cause:\n"
                           : "\nthrown while handling this:\n");
    p.line("exception: ", type_of(level, names.symbols, std::span<char>(room)));
    p.line("what: ", level.what());
    write_code(p, level);
    write_from(p, thrown.trace(i), "thrown from: ", names);
    p.raw("\n");
    if (i == 0 && names.symbols.image != nullptr)
      p.line("image: ", names.symbols.image(std::span<char>(room)));
    write_trace(p, thrown.trace(i), i == 0 ? nullptr : thrown.trace(i - 1), names);
  }
  if (thrown.foreign)
    p.line("\nthrown while handling ", foreign_type);
  if (thrown.more)
    p.line("\n(more causes not shown)");
}

// The layout's top: what happened, each exception inside the one that was thrown while it was
// handled.
template <bool Source>
void write_summary(page& p, const chain& thrown, const sourced<Source>& names) noexcept {
  char room[line_room];
  if (thrown.count == 0) {
    p.raw("<h1>");
    p.raw(foreign_type);
    p.raw("</h1>\n");
  }
  for (std::size_t i = 0; i < thrown.count; ++i) {
    const std::exception& level = *thrown.levels[i];
    const std::string_view what = level.what();
    const std::string_view type = type_of(level, names.symbols, std::span<char>(room));
    if (i != 0)
      p.raw(thrown.root(i) ? "<section><p>It was thrown while handling this, the root cause:</p>\n"
                           : "<section><p>It was thrown while handling this:</p>\n");
    p.raw(i == 0 ? "<h1>" : "<h2>");
    p.text(what.empty() ? type : what);
    p.raw(i == 0 ? "</h1>\n" : "</h2>\n");
    p.begin();
    p.strong(type);
    write_from(p, thrown.trace(i), " <i>thrown from</i> ", names);
    p.end();
    write_code(p, level);
  }
  if (thrown.foreign)
    p.raw("<section><p>It was thrown while handling a type not derived from std::exception."
          "</p></section>");
  if (thrown.more)
    p.raw("<section><p>It has more causes, not shown.</p></section>");
  for (std::size_t i = 1; i < thrown.count; ++i)
    p.raw("</section>");
}

// The page laid out: what happened, then for each exception the calls that led to it, those
// of the first thrown first, since only they are the whole way there; at the end the text.
template <bool Source>
void write_layout(page& p, const http::request_head& head, const chain& thrown,
                  const sourced<Source>& names) noexcept {
  p.raw("<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><title>");
  p.raw(title);
  p.raw("</title><meta name=\"viewport\" content=\"width=device-width\">");
  p.raw(style);
  if constexpr (Source)
    p.raw(code_style);
  p.raw("</style></head>\n<body><p><i>");
  p.raw(title);
  p.raw(": ");
  p.text(head.method);
  p.raw(" ");
  p.text(head.target);
  p.raw("</i></p>\n");
  write_summary(p, thrown, names);
  for (std::size_t i = thrown.count; i-- != 0;) {
    char room[line_room];
    p.raw("<h2 class=\"led\">The calls that led to ");
    p.strong(type_of(*thrown.levels[i], names.symbols, std::span<char>(room)));
    const throw_trace::record* trace = thrown.trace(i);
    if (trace == nullptr) {
      p.raw(" are not known (never thrown, or its record overwritten)</h2>\n");
      continue;
    }
    p.raw(", the latest first");
    if (names.marked && i + 1 == thrown.count)
      p.raw(" (shaded: the application's own code)");
    p.raw(":</h2>\n");
    write_calls(p, *trace, i + 1 == thrown.count ? nullptr : thrown.trace(i + 1), names);
  }
  p.raw("<details class=\"raw\"><summary>All of it as text, with addresses, for a bug report"
        "</summary><pre>");
  p.markup = false;
  write_text(p, head, thrown, names);
  p.raw("</pre></details></body></html>\n");
}

} // namespace

template <bool Source>
void write_error_page(const http::request_head& head, const std::exception* thrown,
                      http::response& rs, const page_symbols& symbols, bool source_lines) noexcept {
  const bool html = wants_html(head);
  page out{.rs = rs, .html = html, .markup = html};
  rs.status = 500;
  const chain levels(thrown);
  sourced<Source> names{{.symbols = symbols, .marked = false}, source_lines};
  for (std::size_t i = 0; i < levels.count && !names.marked; ++i)
    names.marked = levels.traces[i] && classed(*levels.traces[i], symbols);
  rs.content_type = html ? "text/html; charset=utf-8" : "text/plain; charset=utf-8";
  if (html)
    write_layout(out, head, levels, names);
  else
    write_text(out, head, levels, names);
  if (out.cut) {
    // Out of memory part way: the title and why, in plain text, which the response buffer
    // holds (it held the page's start).
    rs.clear_body();
    rs.content_type = "text/plain; charset=utf-8";
    (void)rs.write(title);
    (void)rs.write("\n\n(the page was left out: no memory for it)\n");
  }
}
template void write_error_page<true>(const http::request_head&, const std::exception*,
                                     http::response&, const page_symbols&, bool) noexcept;
template void write_error_page<false>(const http::request_head&, const std::exception*,
                                      http::response&, const page_symbols&, bool) noexcept;

} // namespace vtr::web::detail
