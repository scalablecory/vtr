// Dot-segment removal (RFC 3986 5.2.4), resolution (5.2.2, 5.2.3, 5.3) and normalization
// (6.2.2, 6.2.3), each writing into one block of the caller's arena.
#include <cstring>
#include <vtr/uri/detail/chars.hpp>
#include <vtr/uri/normalize.hpp>

namespace vtr::uri {

namespace {
// Appends to a block sized beforehand: the bounds are proved by the callers' size counts.
struct writer {
  char* out;
  std::size_t size = 0; // bytes written so far
  void put(std::string_view s) noexcept {
    if (!s.empty())
      std::memmove(out + size, s.data(), s.size());
    size += s.size();
  }
  void put(char c) noexcept { out[size++] = c; }
};

// Removes the dot segments of the path written at out[from, size), in place; then, when
// the reference has no authority and the path begins with "//", puts "/." before it so
// that it does not read as one (the header's comment). The block holds two bytes more.
void finish_path(writer& w, std::size_t from, bool has_authority) noexcept {
  const std::span<char> path{w.out + from, w.size - from};
  const std::size_t len = remove_dot_segments({path.data(), path.size()}, path);
  w.size = from + len;
  if (!has_authority && len >= 2 && w.out[from] == '/' && w.out[from + 1] == '/') {
    std::memmove(w.out + from + 2, w.out + from, len);
    w.out[from] = '/';
    w.out[from + 1] = '.';
    w.size += 2;
  }
}

// 5.2.3: the base's path up to its last '/' (or "/" for an empty path under an
// authority), then the reference's.
void merge(writer& w, const reference& base, std::string_view ref_path) noexcept {
  if (base.has_authority && base.path.empty()) {
    w.put('/');
  } else {
    const std::size_t slash = base.path.rfind('/');
    if (slash != std::string_view::npos)
      w.put(base.path.substr(0, slash + 1));
  }
  w.put(ref_path);
}

// A component with each percent-encoding normalized (6.2.2.1, 6.2.2.2): an unreserved
// character decoded, any other escape's hex digits in uppercase; with `lower`, the
// characters (decoded ones too) in lowercase.
void put_normalized(writer& w, std::string_view s, bool lower) noexcept {
  static constexpr char upper_hex[] = "0123456789ABCDEF";
  for (std::size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    if (c == '%') { // parse() checked the escape
      const auto v =
          static_cast<unsigned>(detail::hex_value(s[i + 1]) * 16 + detail::hex_value(s[i + 2]));
      i += 2;
      c = static_cast<char>(v);
      if (!detail::in(c, detail::unreserved)) {
        w.put('%');
        w.put(upper_hex[v >> 4]);
        w.put(upper_hex[v & 15]);
        continue;
      }
    }
    w.put(lower ? detail::to_lower(c) : c);
  }
}

// The default port of http and https (RFC 9110 4.2.1, 4.2.2), or 0 for another scheme.
unsigned default_port(std::string_view scheme) noexcept {
  if (detail::equals_lower(scheme, "http"))
    return 80;
  if (detail::equals_lower(scheme, "https"))
    return 443;
  return 0;
}
} // namespace

std::size_t remove_dot_segments(std::string_view path, std::span<char> out) noexcept {
  // 5.2.4, step 2, with the input as a view that only shrinks from the front (each rule
  // that "replaces a prefix with '/'" keeps a suffix or prefix of it that is "/..."), and
  // the output written at most as far as the input has been read.
  std::size_t written = 0;
  const auto pop = [&]() noexcept { // the last segment and its preceding '/', if any
    while (written > 0 && out[written - 1] != '/')
      --written;
    if (written > 0)
      --written;
  };
  std::string_view in = path;
  while (!in.empty()) {
    if (in.starts_with("../")) { // A
      in.remove_prefix(3);
    } else if (in.starts_with("./")) { // A
      in.remove_prefix(2);
    } else if (in.starts_with("/./")) { // B
      in.remove_prefix(2);
    } else if (in == "/.") { // B
      in = in.substr(0, 1);
    } else if (in.starts_with("/../")) { // C
      in.remove_prefix(3);
      pop();
    } else if (in == "/..") { // C
      in = in.substr(0, 1);
      pop();
    } else if (in == "." || in == "..") { // D
      in = {};
    } else { // E: the first segment, with its leading '/' if any
      const std::size_t end = std::min(in.find('/', 1), in.size());
      std::memmove(out.data() + written, in.data(), end);
      written += end;
      in.remove_prefix(end);
    }
  }
  return written;
}

namespace {
// `rel` resolved against `base_uri`, written at `out`; its length.
std::size_t write_resolved(const reference& base_uri, const reference& rel, char* out) noexcept {
  writer target{out};
  // 5.2.2, strict: T's scheme, then its authority, from the reference when it has them.
  const reference& scheme_from = rel.has_scheme ? rel : base_uri;
  const reference& authority_from = rel.has_scheme || rel.has_authority ? rel : base_uri;
  target.put(scheme_from.scheme);
  target.put(':');
  if (authority_from.has_authority) {
    target.put("//");
    target.put(authority_from.authority);
  }
  const std::size_t path_from = target.size;
  std::string_view query = rel.query;
  bool has_query = rel.has_query;
  if (rel.has_scheme || rel.has_authority || rel.path.starts_with('/')) {
    target.put(rel.path);
    finish_path(target, path_from, authority_from.has_authority);
  } else if (rel.path.empty()) {
    target.put(base_uri.path); // the base's path as it is: no dot removal
    query = rel.has_query ? rel.query : base_uri.query;
    has_query = rel.has_query || base_uri.has_query;
  } else {
    merge(target, base_uri, rel.path);
    finish_path(target, path_from, authority_from.has_authority);
  }
  if (has_query) {
    target.put('?');
    target.put(query);
  }
  if (rel.has_fragment) {
    target.put('#');
    target.put(rel.fragment);
  }
  return target.size;
}

// `ref` in normal form, written at `out`; its length.
std::size_t write_normalized(const reference& ref, char* out) noexcept {
  writer result{out};
  const unsigned default_port_number = ref.has_scheme ? default_port(ref.scheme) : 0;
  if (ref.has_scheme) {
    put_normalized(result, ref.scheme, true);
    result.put(':');
  }
  if (ref.has_authority) {
    const auto auth = parse_authority(ref.authority); // parse() checked it
    result.put("//");
    if (auth->has_userinfo) {
      put_normalized(result, auth->userinfo, false);
      result.put('@');
    }
    put_normalized(result, auth->host, true);
    const auto port = auth->port_number();
    const bool drop_port =
        default_port_number != 0 && (auth->port.empty() || (port && *port == default_port_number));
    if (auth->has_port && !drop_port) {
      result.put(':');
      result.put(auth->port);
    }
  }
  const std::size_t path_from = result.size;
  put_normalized(result, ref.path, false);
  if (ref.has_scheme || ref.has_authority || ref.path.starts_with('/'))
    finish_path(result, path_from, ref.has_authority);
  if (default_port_number != 0 && ref.has_authority && result.size == path_from)
    result.put('/');
  if (ref.has_query) {
    result.put('?');
    put_normalized(result, ref.query, false);
  }
  if (ref.has_fragment) {
    result.put('#');
    put_normalized(result, ref.fragment, false);
  }
  return result.size;
}
} // namespace

std::expected<std::string_view, outcome> resolve(std::string_view base, std::string_view ref,
                                                 alloc::arena& arena) noexcept {
  const auto base_parts = parse(base);
  const auto ref_parts = parse(ref);
  if (!base_parts || !ref_parts || !base_parts->has_scheme)
    return std::unexpected(outcome::malformed);
  // Every byte comes from `base` or `ref` but the merge's '/' and finish_path's "/.".
  auto* out = static_cast<char*>(arena.allocate(base.size() + ref.size() + 3, 1));
  if (out == nullptr)
    return std::unexpected(outcome::no_room);
  return std::string_view(out, write_resolved(*base_parts, *ref_parts, out));
}

std::optional<std::size_t> resolve_into(std::string_view base, std::string_view ref,
                                        std::span<char> out) noexcept {
  const auto base_parts = parse(base);
  const auto ref_parts = parse(ref);
  if (!base_parts || !ref_parts || !base_parts->has_scheme)
    return std::nullopt;
  return write_resolved(*base_parts, *ref_parts, out.data());
}

std::expected<std::string_view, outcome> normalize(std::string_view text,
                                                   alloc::arena& arena) noexcept {
  const auto parts = parse(text);
  if (!parts)
    return std::unexpected(outcome::malformed);
  // Normalizing never lengthens a component; an http path may gain "/", and finish_path
  // "/." (never both: the first is under an authority, the second without one).
  auto* out = static_cast<char*>(arena.allocate(text.size() + 3, 1));
  if (out == nullptr)
    return std::unexpected(outcome::no_room);
  return std::string_view(out, write_normalized(*parts, out));
}

std::optional<std::size_t> normalize_into(std::string_view text, std::span<char> out) noexcept {
  const auto parts = parse(text);
  if (!parts)
    return std::nullopt;
  return write_normalized(*parts, out.data());
}

} // namespace vtr::uri
