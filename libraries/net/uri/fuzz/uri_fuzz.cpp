// Fuzzes every uri entry point with one input, checking properties rather than crashes
// alone:
//   - parse(): a reference recomposes to exactly the text parsed;
//   - parse_authority() and authority::port_number(): on every authority parsed, the port's
//     number is its digits' value when there are digits and it is at most 65535;
//   - parse_target(): agrees with parse() on absolute-form, every form recomposes to the
//     target, and an http or https target has a host;
//   - split_absolute_target(): takes exactly the absolute-form targets with an authority
//     parse_target() takes, and gives their path and query;
//   - is_ipv6(): agrees with a second implementation written side by side of the "::", as
//     RFC 3986 3.2.2's grammar reads;
//   - decode(): agrees with decoded_size(), decode_into() and decodes_to() (all escapes,
//     and only unreserved ones);
//   - path_segments: the segments and their '/' rebuild the path;
//   - query_params: the parameters rebuild the query without its '&', and find() of a
//     parameter's decoded name returns that parameter or an earlier one of that name;
//   - normalize(): the result parses, and normalizing it again changes nothing;
//   - resolve(): against a fixed base, and against the input's first half as the base, the
//     result parses as a URI;
//   - remove_dot_segments(): an absolute path comes out absolute, with no "." or ".."
//     segment left;
//   - encode(): decodes to the input, whole in both readings of '+', and agrees with the
//     arena's form;
//   - find_mistake(): finds one exactly where parse() refuses, behind bytes that are fine, and
//     explain() has no byte but printable ASCII and nothing that stands before an '@';
//   - resolve_same_origin(): what it keeps is absolute, on the site, has no name, and holds no
//     byte that a browser reads otherwise; the arena's form agrees;
//   - with_query() and form: what is set is what is read back, and the rest stays;
//     with_path(): the last segment decodes to the name;
//   - site: it takes exactly the addresses on which "/" stays, and itself stays on it;
//     with_host(): only the authority changes, and it takes each host with a good port;
//     without_fragment(): no '#' is left, and an address stays one;
//   - follow_redirect(): it gives an http or https address with a host, a port and no name,
//     never leaves https, and says "same origin" when same_origin() does.
// Only `site` and with_host() throw for some of these inputs, one kind each, caught here; every
// other outcome of the library is a value.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/uri/redirect.hpp>
#include <vtr/uri/text.hpp>

using namespace vtr;

namespace {
void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

// port_number() against the port's digits, read here without a cap but a saturating one.
void check_port(const uri::authority& a) {
  std::uint32_t value = 0;
  for (const char c : a.port)
    value = std::min<std::uint32_t>(value * 10 + static_cast<std::uint32_t>(c - '0'), 1u << 20);
  const auto p = a.port_number();
  check(p.has_value() == (a.has_port && !a.port.empty() && value <= 65535));
  check(!p || *p == value);
}

bool is_http(std::string_view scheme) {
  std::string lower(scheme);
  for (char& c : lower)
    c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  return lower == "http" || lower == "https";
}

// split_absolute_target() against parse_target(): it takes exactly the absolute-form
// targets with an authority that parse_target takes, and gives their path and query.
void fuzz_split(std::string_view s) {
  const auto light = uri::split_absolute_target(s);
  const auto full = uri::parse_target(s, "GET");
  const bool full_takes =
      full && full->form == uri::target_form::absolute && full->ref.has_authority;
  check(light.has_value() == full_takes);
  if (full_takes)
    check(light->path == full->ref.path && light->query == full->ref.query &&
          light->has_query == full->ref.has_query);
}

// The IPv6address grammar as RFC 3986 3.2.2 writes it, side by side of the "::": the
// reference is_ipv6() is checked against (a second implementation, kept for the fuzzer).
int reference_groups(std::string_view side, bool tail) {
  if (side.empty())
    return 0;
  int groups = 0;
  for (;;) {
    const std::size_t colon = side.find(':');
    const std::string_view group = side.substr(0, colon);
    const bool last = colon == std::string_view::npos;
    if (last && tail && group.find('.') != std::string_view::npos)
      return uri::is_ipv4(group) ? groups + 2 : -1;
    if (group.empty() || group.size() > 4 ||
        group.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos)
      return -1;
    ++groups;
    if (last)
      return groups;
    side.remove_prefix(colon + 1);
  }
}
bool reference_ipv6(std::string_view text) {
  const std::size_t gap = text.find("::");
  if (gap == std::string_view::npos)
    return reference_groups(text, true) == 8;
  const std::string_view left = text.substr(0, gap), right = text.substr(gap + 2);
  if (right.find("::") != std::string_view::npos)
    return false;
  const int before = reference_groups(left, false), after = reference_groups(right, true);
  return before >= 0 && after >= 0 && before + after <= 7;
}

void fuzz_ipv6(std::string_view s) {
  check(uri::is_ipv6(s) == reference_ipv6(s));
  // Inside brackets too, as an authority's host.
  if (const std::size_t open = s.find('['), close = s.find(']');
      open < close && close != std::string_view::npos)
    check(uri::is_ipv6(s.substr(open + 1, close - open - 1)) ==
          reference_ipv6(s.substr(open + 1, close - open - 1)));
}

void fuzz_parse(std::string_view s) {
  const auto r = uri::parse(s);
  if (r) {
    std::string out(r->size(), '\0');
    check(r->write(out) == s.size() && out == s);
    if (r->has_authority) {
      const auto a = uri::parse_authority(r->authority);
      check(a.has_value());
      check_port(*a);
    }
  }
  if (const auto a = uri::parse_authority(s))
    check_port(*a);
  for (const std::string_view method : {"GET", "CONNECT", "OPTIONS"}) {
    const auto t = uri::parse_target(s, method);
    if (!t)
      continue;
    std::string out(t->size(), '\0');
    check(t->write(out) == s.size() && out == s);
    if (t->form == uri::target_form::absolute) {
      check(r && r->is_absolute());
      if (is_http(t->ref.scheme))
        check(t->ref.has_authority && !uri::parse_authority(t->ref.authority)->host.empty());
    }
    if (t->form == uri::target_form::authority)
      check(t->ref.authority == s && !uri::parse_authority(s)->host.empty());
    if (t->form == uri::target_form::origin) {
      check(t->ref.size() == s.size());
      check(!t->ref.has_authority && t->ref.path.starts_with('/'));
    }
  }
  fuzz_split(s);
}

void fuzz_query(std::string_view s) {
  const std::size_t mark = s.find('?');
  const std::string_view query = mark == std::string_view::npos ? s : s.substr(mark + 1);
  std::string without_amp, rebuilt;
  for (const char c : query)
    if (c != '&')
      without_amp += c;
  alloc::testing::test_memory memory; // every allocation a heap run of its exact size
  alloc::arena arena(memory);
  const uri::query_params params(query);
  for (const uri::query_param p : params) {
    check(p.name.find_first_of("&=") == std::string_view::npos);
    check(p.value.find('&') == std::string_view::npos && (p.has_value || p.value.empty()));
    rebuilt += p.name;
    if (p.has_value) {
      rebuilt += '=';
      rebuilt += p.value;
    }
    arena.reset();
    const auto name = uri::decode(p.name, arena, uri::plus::space);
    if (!name)
      continue;
    const auto found = params.find(*name);
    check(found && found->name.data() <= p.name.data() &&
          uri::decodes_to(found->name, *name, uri::plus::space));
  }
  check(rebuilt == without_amp);
}

void fuzz_decode(std::string_view s) {
  alloc::testing::test_memory memory; // every allocation a heap run of its exact size
  alloc::arena arena(memory);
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
    // Only unreserved escapes: equal exactly when every escape stands for an unreserved byte.
    bool unreserved_only = true;
    for (std::size_t i = 0, j = 0; i < s.size(); ++i, ++j) {
      if (s[i] != '%')
        continue;
      const auto c = static_cast<unsigned char>((*d)[j]); // what the escape decoded to
      unreserved_only = unreserved_only &&
                        ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~');
      i += 2;
    }
    check(uri::decodes_to(s, *d, p, uri::escapes::unreserved) == unreserved_only);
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
  // Every allocation a heap run of exactly the size asked, so a write past it is out of
  // bounds (ASan); the result's size is checked against the header's bound.
  alloc::testing::test_memory memory;
  alloc::arena arena(memory);
  const auto once = uri::normalize(s, arena);
  check(once.has_value() == uri::parse(s).has_value());
  if (!once)
    return;
  check(once->size() <= s.size() + 3 && uri::parse(*once).has_value());
  const std::string first(*once);
  alloc::arena again(memory);
  const auto twice = uri::normalize(first, again);
  check(twice && *twice == first);
}

void fuzz_resolve(std::string_view s) {
  alloc::testing::test_memory memory; // every allocation a heap run of its exact size
  alloc::arena arena(memory);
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

void fuzz_encode(std::string_view s) {
  alloc::testing::test_memory memory; // every allocation a heap run of its exact size
  alloc::arena arena(memory);
  for (const uri::plus p : {uri::plus::literal, uri::plus::space}) {
    const std::string out = uri::encode(s, p);
    check(out.size() == uri::encoded_size(s, p));
    check(uri::decode(out, p) == s);
    arena.reset();
    const auto in_arena = uri::encode(s, arena, p);
    check(in_arena && *in_arena == out);
  }
  check(uri::decode(uri::encode(s), uri::plus::space) == s);
}

void fuzz_mistake(std::string_view s) {
  const auto wrong = uri::find_mistake(s);
  check(wrong.has_value() == !uri::parse(s));
  const std::string text = uri::explain(s);
  for (const char c : text)
    check(c >= ' ' && c <= '~');
  if (!wrong)
    return;
  check(wrong->offset < s.size() && *uri::describe(wrong->what) != '\0');
  // A name in front of any address, whatever is wrong with it: the text has nothing of it.
  const std::string secret = "https://Q:Q" + std::string(s) + "Q@x/ ";
  check(uri::explain(secret).find("Q") == std::string::npos);
}

void fuzz_same_origin(std::string_view s) {
  constexpr std::string_view home = "https://shop.example/a/b?c";
  const auto kept = uri::resolve_same_origin(home, s);
  alloc::testing::test_memory memory;
  alloc::arena arena(memory);
  const auto in_arena = uri::resolve_same_origin(home, s, arena);
  check(in_arena.has_value() == kept.has_value());
  if (!kept)
    return;
  check(*in_arena == *kept && arena.used() <= 2 * (home.size() + s.size()) + 9);
  check(kept->starts_with("https://shop.example/"));
  check(kept->find_first_of("\\\t\r\n ") == std::string::npos);
  check(uri::same_origin(home, *kept) && uri::parse(*kept)->userinfo().empty());
}

void fuzz_put_together(std::string_view s) {
  const std::string_view name = s.substr(0, s.size() / 2), value = s.substr(s.size() / 2);
  const std::string link = uri::with_query("/a?x%2f=1&y", {{name, value}});
  const auto parts = uri::parse(link);
  check(parts && uri::form(parts->query).text(name) == value);
  if (name != "x/")
    check(parts->query.starts_with("x%2f=1"));
  if (uri::parse(s)) { // any address: the parameter is set once, and the rest is an address
    const std::string set = uri::with_query(s, {{"q", value}});
    const auto again = uri::parse(set);
    check(again && uri::form(again->query).text("q") == value);
    check(uri::with_query(set, {{"q", value}}) == set);
  }
  if (s.empty() || s == "." || s == "..")
    return;
  const std::string deeper = uri::with_path("https://a/b/", {s});
  check(uri::decode(std::string_view(deeper).substr(deeper.rfind('/') + 1)) == s);
  check(uri::normalize(deeper)->starts_with("https://a/b/"));
}

void fuzz_site(std::string_view s) {
  std::optional<uri::site> home;
  try {
    home.emplace(s);
  } catch (const vtr::invalid_argument&) {
  }
  check(home.has_value() == uri::resolve_same_origin(s, "/").has_value());
  if (home) {
    check(home->within("") == home->address() && home->within(home->address()) == home->address());
    check(uri::same_origin(home->address(), s));
  }
  const auto old = uri::parse(s);
  std::string moved;
  try {
    moved = uri::with_host(s, "cdn.example:81");
  } catch (const vtr::malformed_data&) {
  }
  check(moved.empty() == (!old || old->host().empty()));
  if (!moved.empty()) {
    const auto now = uri::parse(moved);
    check(now && now->authority == "cdn.example:81" && now->scheme == old->scheme);
    check(now->path == old->path && now->query == old->query && now->fragment == old->fragment);
  }
  const auto to = uri::parse_authority(s);
  bool taken = true;
  try {
    check(uri::parse(uri::with_host("https://a/b", s))->authority == s);
  } catch (const vtr::invalid_argument&) {
    taken = false;
  }
  check(taken == (to && !to->host.empty() && !to->has_userinfo &&
                  (to->port.empty() || to->port_number().has_value())));
  const std::string_view cut = uri::without_fragment(s);
  check(cut.data() == s.data() && cut.find('#') == std::string_view::npos);
  check(!old || uri::parse(cut).has_value());
}

void fuzz_redirect(std::string_view s) {
  const std::string_view half = s.substr(0, s.size() / 2), rest = s.substr(s.size() / 2);
  const std::pair<std::string_view, std::string_view> pairs[] = {
      {"https://ann:pw@shop.example/a/b?c#d", s}, {"http://shop.example:8080", s}, {half, rest}};
  for (const auto& [from, location] : pairs) {
    alloc::testing::test_memory memory; // every allocation a heap run of its exact size
    alloc::arena arena(memory);
    const auto next = uri::follow_redirect(from, location, arena);
    check(arena.used() <= 2 * (from.size() + location.size()) + 6);
    if (!next) {
      check(next.error() != uri::redirect_refusal::no_room);
      continue;
    }
    const auto old = uri::parse(from), parts = uri::parse(next->address);
    check(old && parts && is_http(parts->scheme) && parts->userinfo().empty());
    check(parts->authority.find('@') == std::string_view::npos && !parts->host().empty());
    check(parts->port().value_or(0) != 0);
    check(old->scheme.size() != 5 || parts->scheme.size() == 5); // https stays https
    check(next->same_origin == uri::same_origin(from, next->address));
    check(next->address.find_first_of("\\\t\r\n ") == std::string_view::npos);
    check(!old->has_fragment || parts->has_fragment);
  }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 4096)
    return 0;
  const std::string_view s(reinterpret_cast<const char*>(data), size);
  fuzz_parse(s);
  fuzz_ipv6(s);
  fuzz_decode(s);
  fuzz_segments(s);
  fuzz_query(s);
  fuzz_normalize(s);
  fuzz_resolve(s);
  fuzz_dots(s);
  fuzz_encode(s);
  fuzz_mistake(s);
  fuzz_same_origin(s);
  fuzz_put_together(s);
  fuzz_site(s);
  fuzz_redirect(s);
  return 0;
}
