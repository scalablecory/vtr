// Fuzzes every uri entry point with one input, checking properties rather than crashes
// alone:
//   - parse(): a reference recomposes to exactly the text parsed;
//   - parse_target(): agrees with parse() on absolute-form, and its parts recompose;
//   - decode(): agrees with decoded_size(), decode_into() and decodes_to();
//   - path_segments: the segments and their '/' rebuild the path;
//   - normalize(): the result parses, and normalizing it again changes nothing;
//   - resolve(): against a fixed base, and against the input's first half as the base, the
//     result parses as a URI;
//   - remove_dot_segments(): an absolute path comes out absolute, with no "." or ".."
//     segment left.
// Nothing here throws: every outcome of the library is a value.
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <vtr/allocators/arena.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/uri/uri.hpp>

using namespace vtr;

namespace {
void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

void fuzz_parse(std::string_view s) {
  const auto r = uri::parse(s);
  if (r) {
    std::string out(r->size(), '\0');
    check(r->write(out) == s.size() && out == s);
    if (r->has_authority)
      check(uri::parse_authority(r->authority).has_value());
  }
  for (const std::string_view method : {"GET", "CONNECT", "OPTIONS"}) {
    const auto t = uri::parse_target(s, method);
    if (!t)
      continue;
    if (t->form == uri::target_form::absolute)
      check(r && r->is_absolute());
    if (t->form == uri::target_form::origin) {
      check(t->ref.size() == s.size());
      check(!t->ref.has_authority && t->ref.path.starts_with('/'));
    }
  }
}

void fuzz_decode(std::string_view s) {
  std::vector<std::byte> room(s.size()); // the decoded size is at most the input's
  alloc::span_arena arena(room);
  for (const uri::plus p : {uri::plus::literal, uri::plus::space}) {
    arena.reset();
    const auto size = uri::decoded_size(s);
    const auto d = uri::decode(s, arena, p);
    check(d.has_value() == size.has_value());
    if (!d) {
      check(d.error() == uri::outcome::invalid_escape && arena.used() == 0);
      continue;
    }
    check(d->size() == *size && d->size() <= s.size());
    check(uri::decodes_to(s, *d, p));
    std::string copy(s);
    const auto n = uri::decode_into(copy, copy, p);
    check(n && *n == d->size() && std::string_view(copy).substr(0, *n) == *d);
  }
}

void fuzz_segments(std::string_view s) {
  const std::string_view path = s.substr(0, s.find_first_of("?#"));
  std::string rebuilt = path.starts_with('/') ? "/" : "";
  bool first = true;
  for (const std::string_view seg : uri::path_segments(path)) {
    check(seg.find('/') == std::string_view::npos);
    if (!first)
      rebuilt += '/';
    rebuilt += seg;
    first = false;
  }
  check(rebuilt == path);
}

void fuzz_normalize(std::string_view s) {
  // Each arena exactly as large as the header's bound.
  std::vector<std::byte> room(s.size() + 3);
  alloc::span_arena arena(room);
  const auto once = uri::normalize(s, arena);
  check(once.has_value() == uri::parse(s).has_value());
  if (!once)
    return;
  check(uri::parse(*once).has_value());
  const std::string first(*once);
  std::vector<std::byte> again_room(first.size() + 3);
  alloc::span_arena again(again_room);
  const auto twice = uri::normalize(first, again);
  check(twice && *twice == first);
}

void fuzz_resolve(std::string_view s) {
  std::vector<std::byte> room(18 + s.size() + 3); // the fixed base's 18 bytes, the bound
  alloc::span_arena arena(room);
  const std::string_view half = s.substr(0, s.size() / 2), rest = s.substr(s.size() / 2);
  const std::pair<std::string_view, std::string_view> pairs[] = {{"http://a/b/c/d;p?q", s},
                                                                 {half, rest}};
  for (const auto& [base, ref] : pairs) {
    arena.reset();
    const auto r = uri::resolve(base, ref, arena);
    if (!r)
      continue;
    check(r->size() <= base.size() + ref.size() + 3);
    const auto parsed = uri::parse(*r);
    check(parsed && parsed->has_scheme);
  }
}

void fuzz_dots(std::string_view s) {
  if (!s.starts_with('/'))
    return;
  std::string out(s.size(), '\0');
  out.resize(uri::remove_dot_segments(s, out));
  check(out.starts_with('/'));
  for (const std::string_view seg : uri::path_segments(out))
    check(seg != "." && seg != "..");
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 4096)
    return 0;
  const std::string_view s(reinterpret_cast<const char*>(data), size);
  fuzz_parse(s);
  fuzz_decode(s);
  fuzz_segments(s);
  fuzz_normalize(s);
  fuzz_resolve(s);
  fuzz_dots(s);
  return 0;
}
