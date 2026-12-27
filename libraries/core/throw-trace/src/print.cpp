// The printing of a trace (print.hpp): the text, the same on every system. What names an
// address and takes a line is the system's (printer.hpp).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <vtr/throw_trace/print.hpp>
#include <vtr/throw_trace/printer.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace vtr::throw_trace::detail {
namespace {

constexpr std::size_t max_text = 1024; // of a line and of what(), in bytes
constexpr int max_causes = 8;

// The length of the well-formed UTF-8 character that `text` starts with (Unicode 15, table
// 3-7), or 0 when it starts with none or with a control character.
std::size_t printable(std::string_view text) noexcept {
  const auto at = [&](std::size_t i) {
    return i < text.size() ? static_cast<unsigned char>(text[i]) : 0U;
  };
  const auto follows = [&](std::size_t i) { return (at(i) & 0xc0U) == 0x80U; };
  const unsigned first = at(0);
  if (first < 0x80)
    return first >= 0x20 && first != 0x7f ? 1 : 0;
  if (first >= 0xc2 && first <= 0xdf) // from U+00A0: those before are control characters
    return follows(1) && (first != 0xc2 || at(1) >= 0xa0) ? 2 : 0;
  if (first >= 0xe0 && first <= 0xef)
    return follows(1) && follows(2) && (first != 0xe0 || at(1) >= 0xa0) &&
                   (first != 0xed || at(1) < 0xa0)
               ? 3
               : 0;
  if (first >= 0xf0 && first <= 0xf4)
    return follows(1) && follows(2) && follows(3) && (first != 0xf0 || at(1) >= 0x90) &&
                   (first != 0xf4 || at(1) < 0x90)
               ? 4
               : 0;
  return 0;
}

// One line in the making, and where the finished ones go. A line too long for its room is
// cut, with "..." at its end.
class writer {
public:
  explicit writer(line_sink sink) noexcept : sink_(sink) {}

  void put(std::string_view text) noexcept {
    while (!text.empty()) {
      const std::size_t size = printable(text);
      if (size != 0) {
        raw(text.substr(0, size));
      } else {
        const auto byte = static_cast<unsigned char>(text.front());
        const char escaped[4] = {'\\', 'x', digits[byte >> 4], digits[byte & 15U]};
        raw({escaped, sizeof escaped});
      }
      text.remove_prefix(std::max<std::size_t>(size, 1));
    }
  }
  void number(std::uint64_t value, unsigned base) noexcept {
    char text[20];
    std::size_t at = sizeof text;
    do
      text[--at] = digits[value % base];
    while ((value /= base) != 0);
    raw({text + at, sizeof text - at});
  }
  // Hands the line on, unless its taker has said that it wants no more.
  void end() noexcept {
    if (cut_)
      size_ = static_cast<std::size_t>(std::copy_n("...", cut_bytes, line_ + size_) - line_);
    more_ = more_ && sink_.line(sink_.to, {line_, size_});
    size_ = 0;
    cut_ = false;
  }

private:
  static constexpr char digits[] = "0123456789abcdef";
  static constexpr std::size_t cut_bytes = 3;

  // The whole of `text` or none of it, so that no character is cut in two.
  void raw(std::string_view text) noexcept {
    cut_ = cut_ || text.size() > sizeof line_ - cut_bytes - size_;
    if (cut_)
      return;
    std::copy(text.begin(), text.end(), line_ + size_);
    size_ += text.size();
  }

  line_sink sink_;
  char line_[max_text];
  std::size_t size_ = 0; // of the line so far
  bool cut_ = false;     // something of the line had no room
  bool more_ = true;     // the sink takes further lines
};

// What the frames of one exception need besides the writer.
struct frames {
  writer& out;
  bool& image_said;      // the program's build and start are printed, once for all causes
  bool task = false;     // these are waiting tasks, not calls
  std::uintptr_t pc = 0; // the address the places are for
  unsigned count = 0;    // calls printed
};

void put_address(writer& out, std::uintptr_t address) noexcept {
  out.put("0x");
  out.number(address, 16);
}

void put_note(writer& out, std::string_view note) noexcept {
  out.put(note);
  out.end();
}

// Which build this is and where it was loaded, before the first bare address:
// tools/symbolize/symbolize.py applies such a line to the frames after it.
void put_image(writer& out) noexcept {
  char room[96];
  if (const std::string_view line = program_line(room); !line.empty()) {
    out.put("image: ");
    put_note(out, line);
  }
}

void put_place(void* to, const place& at) noexcept {
  frames& f = *static_cast<frames*>(to);
  writer& out = f.out;
  if (at.function.empty() && at.module.empty() && !f.image_said) {
    f.image_said = true;
    put_image(out);
  }
  // vtr's own, which starts a task that nobody awaits (vtr/coro/detached.hpp). Its parameters
  // are not in a Windows program's names.
  if (f.task && at.function.starts_with("vtr::detail::run_detached"))
    return;
  if (f.task && !at.function.empty()) {
    out.put("  task ");
  } else {
    out.put("  #");
    out.number(f.count++, 10);
    out.put(" ");
  }
  if (!at.function.empty()) {
    out.put(at.function);
  } else {
    put_address(out, f.pc);
    if (!at.module.empty()) {
      out.put(" (");
      out.put(at.module);
      out.put("+");
      put_address(out, at.offset);
      out.put(")");
    }
    if (f.task)
      out.put(" (awaited)"); // symbolize.py's mark for a function's start
  }
  if (!at.file.empty()) {
    out.put(" at ");
    out.put(at.file);
    out.put(":");
    out.number(at.line, 10);
  }
  out.end();
}

#if VTR_ASYNC_FRAMES
// The last place handed for an address, copied: the function itself, without the calls
// inlined there.
struct last_place {
  char function[256];
  char file[256];
  place at;
};
std::string_view copy_into(std::string_view text, std::span<char> out) noexcept {
  const std::size_t size = std::min(text.size(), out.size());
  std::copy_n(text.begin(), size, out.begin());
  return {out.data(), size};
}
void keep_last(void* to, const place& at) noexcept {
  last_place& last = *static_cast<last_place*>(to);
  last.at = at;
  last.at.function = copy_into(at.function, last.function);
  last.at.file = copy_into(at.file, last.file);
}

// A waiting task's line. `awaiter` is its frame's function (awaited.cpp), or with the full
// tier the place in it that waits, one byte into the call: looked up as the return address one
// byte on, the second has its call's line, and the first none, since no call returns to a
// function's second byte (no call instruction is one byte long). The functions inlined at the call
// (the awaiter's) are left out: the line is the task's own.
void put_task(frames& f, std::uintptr_t awaiter) noexcept {
  last_place last;
  places_at(awaiter + 1, true, {keep_last, &last});
  if (!last.at.module.empty())
    last.at.offset -= 1;
  f.pc = awaiter;
  put_place(&f, last.at);
}
#else
// A waiting task's line: `awaiter` is its frame's function (awaited.cpp).
void put_task(frames& f, std::uintptr_t awaiter) noexcept {
  f.pc = awaiter;
  places_at(f.pc, false, {put_place, &f});
}
#endif

// "TYPE: what()", its further lines indented further than a frame is.
void put_heading(writer& out, const view& thrown) noexcept {
  char name[256];
  out.put(name_of(*thrown.type, name));
  if (thrown.exception == nullptr) {
    out.end();
    return;
  }
  out.put(": ");
  const char* const what = thrown.exception->what();
  std::size_t size = 0;
  while (what != nullptr && size < max_text && what[size] != '\0')
    ++size;
  if (size == 0) {
    put_note(out, "(no text)");
    return;
  }
  std::string_view text(what, size);
  const bool cut = size == max_text && what[size] != '\0';
  while (true) {
    const std::size_t line = std::min(text.find('\n'), text.size());
    out.put(text.substr(0, line));
    text.remove_prefix(std::min(line + 1, text.size()));
    if (text.empty())
      break;
    out.end();
    out.put("    ");
  }
  if (cut)
    out.put("...");
  out.end();
}

// The frames and tasks of the exception's throw.
void put_trace(writer& out, const void* object, bool& image_said) noexcept {
  const std::optional<record> trace = find_at(object);
  if (!trace) {
    out.put("  (no trace");
    if (const std::uint32_t lost = dropped_in_all(); lost != 0) {
      out.put("; throws that found no memory for theirs: ");
      out.number(lost, 10);
    }
    put_note(out, ")");
    return;
  }
  frames calls{.out = out, .image_said = image_said};
  for (std::size_t i = 0; i < trace->count; ++i) {
    calls.pc = trace->frames[i];
    places_at(calls.pc, true, {put_place, &calls});
  }
  if (trace->truncated) {
    out.put("  (and their callers: a trace holds ");
    out.number(max_frames, 10);
    put_note(out, ")");
  }
  calls.task = true;
  for (std::size_t i = 0; i < trace->awaited; ++i)
    put_task(calls, trace->awaiters[i]);
  if (trace->awaited_truncated)
    put_note(out, "  (and the tasks that wait for these)");
}

void print_view(view thrown, line_sink sink) noexcept {
  writer out(sink);
  if (thrown.object == nullptr) {
    put_note(out, "no C++ exception");
    return;
  }
  bool image_said = false;
  for (int cause = 0;; ++cause) {
    put_heading(out, thrown);
    put_trace(out, thrown.object, image_said);
    if (thrown.nested == nullptr)
      break;
    // The nest keeps its cause alive, so the view outlives this pointer.
    thrown = view_of(thrown.nested->nested_ptr());
    if (thrown.object == nullptr)
      break;
    if (cause == max_causes) {
      put_note(out, "(and more causes)");
      break;
    }
    out.put("caused by ");
  }
}

constexpr line_sink standard{[](void*, std::string_view text) noexcept {
                               char line[max_text + 1];
                               std::copy(text.begin(), text.end(), line);
                               line[text.size()] = '\n';
                               write_line({line, text.size() + 1});
                               return true;
                             },
                             nullptr};

} // namespace

void print_to(const view& thrown) noexcept { print_view(thrown, standard); }
void print_tasks(std::string_view heading, const std::uintptr_t* frames, std::size_t count,
                 bool more) noexcept {
  writer out(standard);
  put_note(out, heading);
  bool image_said = false;
  struct frames calls{.out = out, .image_said = image_said, .task = true};
  for (std::size_t i = 0; i < count; ++i)
    put_task(calls, frames[i]);
  if (more)
    put_note(out, "  (and the tasks that wait for these)");
}
void print_to(const std::exception& thrown, line_sink sink) noexcept {
  print_view(view_of(thrown), sink);
}
void print_to(const std::exception_ptr& thrown, line_sink sink) noexcept {
  print_view(view_of(thrown), sink);
}

} // namespace vtr::throw_trace::detail

namespace vtr::throw_trace {

void print(const std::exception& thrown) noexcept { detail::print_to(thrown, detail::standard); }
void print(const std::exception_ptr& thrown) noexcept {
  detail::print_to(thrown, detail::standard);
}

} // namespace vtr::throw_trace
