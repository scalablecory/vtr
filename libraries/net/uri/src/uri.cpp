// RFC 3986 parsing: the reference's split (Appendix B) with each component checked against
// its grammar (Appendix A), the authority and its hosts (3.2), and HTTP's target forms
// (RFC 9112 3.2).
#include <cstring>
#include <vtr/uri/detail/chars.hpp>
#include <vtr/uri/uri.hpp>

namespace vtr::uri {

namespace {
using detail::in;

// Every character of `text` is in `classes` or starts a valid percent-encoding (2.1).
bool valid_chars(std::string_view text, std::uint8_t classes) noexcept {
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (in(c, classes))
      continue;
    if (c != '%' || text.size() - i < 3 || !in(text[i + 1], detail::hex) ||
        !in(text[i + 2], detail::hex))
      return false;
    i += 2;
  }
  return true;
}

constexpr std::uint8_t pchar = detail::unreserved | detail::sub_delim | detail::colon_at;
constexpr std::uint8_t query_chars = pchar | detail::slash_question;

// path = *( "/" / pchar ). The class admits '?' too, but every caller has already ended the
// path at the first '?'.
bool valid_path(std::string_view path) noexcept { return valid_chars(path, query_chars); }

// scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) (3.1)
bool valid_scheme(std::string_view s) noexcept {
  if (s.empty() || !in(s[0], detail::alpha))
    return false;
  for (const char c : s)
    if (!in(c, detail::scheme_char))
      return false;
  return true;
}

// h16 = 1*4HEXDIG
bool is_h16(std::string_view s) noexcept {
  if (s.empty() || s.size() > 4)
    return false;
  for (const char c : s)
    if (!in(c, detail::hex))
      return false;
  return true;
}

// The groups of one side of an IPv6 address's "::" (or of the whole address without one):
// h16 separated by single colons, the last one possibly an IPv4address when `tail` is true
// (counted as two groups). -1 when malformed. An empty side has none.
int ipv6_groups(std::string_view side, bool tail) noexcept {
  if (side.empty())
    return 0;
  int groups = 0;
  for (;;) {
    const std::size_t colon = side.find(':');
    const std::string_view group = side.substr(0, colon);
    if (colon == std::string_view::npos) {
      if (tail && group.find('.') != std::string_view::npos)
        return is_ipv4(group) ? groups + 2 : -1;
      return is_h16(group) ? groups + 1 : -1;
    }
    if (!is_h16(group))
      return -1;
    ++groups;
    side.remove_prefix(colon + 1);
  }
}

// IPvFuture = "v" 1*HEXDIG "." 1*( unreserved / sub-delims / ":" ) (3.2.2; the "v" is
// case-insensitive, as every ABNF string is).
bool is_ipv_future(std::string_view s) noexcept {
  if (s.size() < 4 || (s[0] != 'v' && s[0] != 'V'))
    return false;
  std::size_t i = 1;
  while (i < s.size() && in(s[i], detail::hex))
    ++i;
  if (i == 1 || i + 1 >= s.size() || s[i] != '.')
    return false;
  for (++i; i < s.size(); ++i)
    if (!in(s[i], detail::unreserved | detail::sub_delim) && s[i] != ':')
      return false;
  return true;
}

// The host of an authority (3.2.2), its kind into `out`.
bool valid_host(std::string_view host, host_kind& out) noexcept {
  if (!host.empty() && host.front() == '[') {
    if (host.size() < 2 || host.back() != ']')
      return false;
    const std::string_view inner = host.substr(1, host.size() - 2);
    if (is_ipv6(inner)) {
      out = host_kind::ipv6;
      return true;
    }
    out = host_kind::ipv_future;
    return is_ipv_future(inner);
  }
  // reg-name = *( unreserved / pct-encoded / sub-delims ); an IPv4address is one too, and
  // takes precedence (3.2.2: "the IPv4address rule").
  out = is_ipv4(host) ? host_kind::ipv4 : host_kind::reg_name;
  return valid_chars(host, detail::unreserved | detail::sub_delim);
}

bool all_digits(std::string_view s) noexcept {
  for (const char c : s)
    if (c < '0' || c > '9')
      return false;
  return true;
}
} // namespace

bool is_ipv4(std::string_view text) noexcept {
  // dec-octet = DIGIT / %x31-39 DIGIT / "1" 2DIGIT / "2" %x30-34 DIGIT / "25" %x30-35
  for (int octet = 0; octet < 4; ++octet) {
    std::size_t n = 0;
    unsigned value = 0;
    while (n < text.size() && n < 4 && text[n] >= '0' && text[n] <= '9')
      value = value * 10 + static_cast<unsigned>(text[n++] - '0');
    if (n == 0 || n > 3 || value > 255 || (n > 1 && text[0] == '0'))
      return false;
    text.remove_prefix(n);
    if (octet < 3) {
      if (text.empty() || text[0] != '.')
        return false;
      text.remove_prefix(1);
    }
  }
  return text.empty();
}

bool is_ipv6(std::string_view text) noexcept {
  // 3.2.2: eight groups (an IPv4address at the end counting two), or fewer with one "::"
  // standing for at least one group of zeros.
  const std::size_t gap = text.find("::");
  if (gap == std::string_view::npos)
    return ipv6_groups(text, true) == 8;
  const std::string_view left = text.substr(0, gap), right = text.substr(gap + 2);
  if (right.find("::") != std::string_view::npos)
    return false;
  const int before = ipv6_groups(left, false), after = ipv6_groups(right, true);
  return before >= 0 && after >= 0 && before + after <= 7;
}

std::optional<std::uint16_t> authority::port_number() const noexcept {
  if (!has_port || port.empty())
    return std::nullopt;
  unsigned value = 0;
  for (const char c : port) {
    value = value * 10 + static_cast<unsigned>(c - '0');
    if (value > 65535)
      return std::nullopt;
  }
  return static_cast<std::uint16_t>(value);
}

std::optional<authority> parse_authority(std::string_view text) noexcept {
  authority parts;
  // userinfo = *( unreserved / pct-encoded / sub-delims / ":" ): it holds no '@', and
  // nothing after it may, so the first '@' ends it.
  if (const std::size_t at = text.find('@'); at != std::string_view::npos) {
    parts.userinfo = text.substr(0, at);
    parts.has_userinfo = true;
    // colon_at admits '@' as well, but the userinfo ends at the first one.
    if (!valid_chars(parts.userinfo, detail::unreserved | detail::sub_delim | detail::colon_at))
      return std::nullopt;
    text.remove_prefix(at + 1);
  }
  // The host ends at the ':' before the port: after the ']' of an IP literal, else at the
  // first ':' (a reg-name or IPv4address holds none).
  std::size_t host_end = 0;
  if (!text.empty() && text.front() == '[') {
    host_end = text.find(']');
    if (host_end == std::string_view::npos)
      return std::nullopt;
    ++host_end;
  } else {
    host_end = std::min(text.find(':'), text.size());
  }
  parts.host = text.substr(0, host_end);
  if (host_end < text.size()) {
    if (text[host_end] != ':')
      return std::nullopt;
    parts.port = text.substr(host_end + 1);
    parts.has_port = true;
    if (!all_digits(parts.port)) // port = *DIGIT
      return std::nullopt;
  }
  if (!valid_host(parts.host, parts.kind))
    return std::nullopt;
  return parts;
}

std::optional<reference> parse(std::string_view text) noexcept {
  reference ref;
  // Appendix B: ^(([^:/?#]+):)?(//([^/?#]*))?([^?#]*)(\?([^#]*))?(#(.*))?
  // A ':' before any '/', '?' or '#' ends a scheme; a relative reference's first segment
  // may not hold one (path-noscheme, 4.2), so it is a scheme or the text is malformed.
  const std::size_t delim = text.find_first_of(":/?#");
  if (delim != std::string_view::npos && text[delim] == ':') {
    ref.scheme = text.substr(0, delim);
    ref.has_scheme = true;
    if (!valid_scheme(ref.scheme))
      return std::nullopt;
    text.remove_prefix(delim + 1);
  }
  if (text.starts_with("//")) {
    text.remove_prefix(2);
    const std::size_t end = std::min(text.find_first_of("/?#"), text.size());
    ref.authority = text.substr(0, end);
    ref.has_authority = true;
    if (!parse_authority(ref.authority))
      return std::nullopt;
    text.remove_prefix(end);
  }
  const std::size_t path_end = std::min(text.find_first_of("?#"), text.size());
  ref.path = text.substr(0, path_end);
  text.remove_prefix(path_end);
  // The split assures the path's form: with an authority, empty or beginning with '/'
  // (path-abempty); without one, never beginning with "//" (path-absolute, 3.3), as "//"
  // would have begun an authority.
  if (!valid_path(ref.path))
    return std::nullopt;
  if (text.starts_with('?')) {
    const std::size_t end = std::min(text.find('#'), text.size());
    ref.query = text.substr(1, end - 1);
    ref.has_query = true;
    if (!valid_chars(ref.query, query_chars))
      return std::nullopt;
    text.remove_prefix(end);
  }
  if (text.starts_with('#')) {
    ref.fragment = text.substr(1);
    ref.has_fragment = true;
    if (!valid_chars(ref.fragment, query_chars)) // fragment's grammar is query's
      return std::nullopt;
  }
  return ref;
}

std::size_t reference::size() const noexcept {
  return (has_scheme ? scheme.size() + 1 : 0) + (has_authority ? authority.size() + 2 : 0) +
         path.size() + (has_query ? query.size() + 1 : 0) +
         (has_fragment ? fragment.size() + 1 : 0);
}

std::size_t reference::write(std::span<char> out) const noexcept {
  std::size_t n = 0;
  const auto put = [&](std::string_view s) noexcept {
    if (!s.empty())
      std::memcpy(out.data() + n, s.data(), s.size());
    n += s.size();
  };
  // 5.3: scheme ":", "//" authority, path, "?" query, "#" fragment, each only if defined.
  if (has_scheme) {
    put(scheme);
    put(":");
  }
  if (has_authority) {
    put("//");
    put(authority);
  }
  put(path);
  if (has_query) {
    put("?");
    put(query);
  }
  if (has_fragment) {
    put("#");
    put(fragment);
  }
  return n;
}

std::optional<request_target> parse_target(std::string_view target,
                                           std::string_view method) noexcept {
  request_target out;
  if (method == "CONNECT") {
    // authority-form = uri-host ":" port (RFC 9112 3.2.3)
    // RFC 9110 9.3.6: CONNECT names the host and the port (it has no default).
    const auto a = parse_authority(target);
    if (!a || a->has_userinfo || a->host.empty() || a->port.empty())
      return std::nullopt;
    out.form = target_form::authority;
    out.ref.authority = target;
    out.ref.has_authority = true;
    return out;
  }
  if (target == "*") {
    // asterisk-form, for a server-wide OPTIONS only (RFC 9112 3.2.4)
    if (method != "OPTIONS")
      return std::nullopt;
    out.form = target_form::asterisk;
    return out;
  }
  if (target.starts_with('/')) {
    // origin-form = absolute-path [ "?" query ] (RFC 9112 3.2.1); absolute-path =
    // 1*( "/" segment ) (RFC 9110 4.1), so it holds no '#'.
    const std::size_t q = target.find('?');
    out.ref.path = target.substr(0, q);
    if (!valid_path(out.ref.path))
      return std::nullopt;
    if (q != std::string_view::npos) {
      out.ref.query = target.substr(q + 1);
      out.ref.has_query = true;
      if (!valid_chars(out.ref.query, query_chars))
        return std::nullopt;
    }
    return out;
  }
  // absolute-form = absolute-URI (RFC 9112 3.2.2)
  const auto absolute = parse(target);
  if (!absolute || !absolute->is_absolute())
    return std::nullopt;
  // RFC 9110 4.2.1, 4.2.2: an http or https URI has an authority with a host; a recipient
  // rejects one whose host is empty. An absent authority is empty text, so its host is
  // empty too; parse() checked a present one, so the parse below cannot fail.
  if (detail::equals_lower(absolute->scheme, "http") ||
      detail::equals_lower(absolute->scheme, "https"))
    if (const auto a = parse_authority(absolute->authority); !a || a->host.empty())
      return std::nullopt;
  out.form = target_form::absolute;
  out.ref = *absolute;
  return out;
}

namespace {
// An authority (3.2) as split_absolute_target checks it: parse_authority's grammar but for
// an IP literal's inside, whose characters alone are checked. Whether the host is non-empty
// into `out_has_host`.
bool light_authority(std::string_view text, bool& out_has_host) noexcept {
  if (const std::size_t at = text.find('@'); at != std::string_view::npos) {
    if (!valid_chars(text.substr(0, at), detail::unreserved | detail::sub_delim | detail::colon_at))
      return false;
    text.remove_prefix(at + 1);
  }
  std::size_t host_end = 0;
  if (!text.empty() && text.front() == '[') {
    host_end = text.find(']');
    if (host_end == std::string_view::npos || host_end == 1)
      return false;
    for (const char c : text.substr(1, host_end - 1))
      if (!in(c, detail::unreserved | detail::sub_delim) && c != ':')
        return false;
    ++host_end;
  } else {
    host_end = std::min(text.find(':'), text.size());
    if (!valid_chars(text.substr(0, host_end), detail::unreserved | detail::sub_delim))
      return false;
  }
  out_has_host = host_end != 0;
  if (host_end == text.size())
    return true;
  return text[host_end] == ':' && all_digits(text.substr(host_end + 1));
}
} // namespace

std::optional<origin_parts> split_absolute_target(std::string_view target) noexcept {
  // absolute-URI = scheme ":" hier-part [ "?" query ] (3, 4.3), here with "//" authority.
  // A fragment needs no check of its own: no character class below admits '#'.
  const std::size_t colon = target.find_first_of(":/?#");
  if (colon == std::string_view::npos || target[colon] != ':')
    return std::nullopt;
  const std::string_view scheme = target.substr(0, colon);
  std::string_view rest = target.substr(colon + 1);
  if (!valid_scheme(scheme) || !rest.starts_with("//"))
    return std::nullopt;
  rest.remove_prefix(2);
  const std::size_t authority_end = std::min(rest.find_first_of("/?"), rest.size());
  bool has_host = false;
  if (!light_authority(rest.substr(0, authority_end), has_host))
    return std::nullopt;
  // RFC 9110 4.2.1, 4.2.2: an http or https URI's host is not empty.
  if (!has_host && (detail::equals_lower(scheme, "http") || detail::equals_lower(scheme, "https")))
    return std::nullopt;
  rest.remove_prefix(authority_end);
  origin_parts out;
  const std::size_t mark = rest.find('?');
  out.path = rest.substr(0, mark);
  if (!valid_path(out.path))
    return std::nullopt;
  if (mark != std::string_view::npos) {
    out.query = rest.substr(mark + 1);
    out.has_query = true;
    if (!valid_chars(out.query, query_chars))
      return std::nullopt;
  }
  return out;
}

std::size_t request_target::size() const noexcept {
  return form == target_form::authority  ? ref.authority.size()
         : form == target_form::asterisk ? 1
                                         : ref.size();
}

std::size_t request_target::write(std::span<char> out) const noexcept {
  if (form == target_form::asterisk) {
    out[0] = '*';
    return 1;
  }
  if (form != target_form::authority)
    return ref.write(out);
  if (!ref.authority.empty())
    std::memcpy(out.data(), ref.authority.data(), ref.authority.size());
  return ref.authority.size();
}

} // namespace vtr::uri
