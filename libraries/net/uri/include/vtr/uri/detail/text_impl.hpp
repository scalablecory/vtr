// The bodies of text.hpp: inline, so that the library itself needs no `std::string`.
#pragma once

#include <utility>
#include <vtr/uri/text.hpp>

namespace vtr::uri {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_no_address() {
  vtr::raise<vtr::malformed_data>(vtr::errc::malformed);
}

inline void append_encoded(std::string& out, std::string_view text, plus mode = plus::literal) {
  const std::size_t before = out.size();
  const std::size_t size = encoded_size(text, mode);
  out.resize(before + size);
  (void)encode_into(text, {out.data() + before, size}, mode);
}

// The reference up to its path, as it is written.
inline std::string up_to_path(const reference& parts) {
  std::string out;
  if (parts.has_scheme)
    out.append(parts.scheme) += ':';
  if (parts.has_authority)
    out.append("//").append(parts.authority);
  out += parts.path;
  return out;
}

} // namespace detail

inline std::string encode(std::string_view text, plus mode) {
  std::string out;
  detail::append_encoded(out, text, mode);
  return out;
}

inline std::optional<std::string> decode(std::string_view text, plus mode) {
  const auto size = decoded_size(text);
  if (!size)
    return std::nullopt;
  std::string out(*size, '\0');
  (void)decode_into(text, out, mode);
  return out;
}

inline std::optional<std::string> normalize(std::string_view link) {
  std::string out(link.size() + 3, '\0');
  const auto size = normalize_into(link, out);
  if (!size)
    return std::nullopt;
  out.resize(*size);
  return out;
}

inline std::optional<std::string> resolve(std::string_view base, std::string_view link) {
  std::string out(base.size() + link.size() + 3, '\0');
  const auto size = resolve_into(base, link, out);
  if (!size)
    return std::nullopt;
  out.resize(*size);
  return out;
}

inline std::optional<std::string> resolve_same_origin(std::string_view home,
                                                      std::string_view link) {
  const auto whole = resolve(home, link);
  return whole && stays_on(home, *whole) ? normalize(*whole) : std::nullopt;
}

namespace detail {
// Why `address` is no site's, or nothing.
inline std::optional<site_error> not_a_site(std::string_view address) noexcept {
  const auto parts = parse(address);
  if (!parts)
    return site_error::malformed;
  if (!usual_port(parts->scheme))
    return site_error::no_scheme;
  if (parts->authority.find('@') != std::string_view::npos)
    return site_error::has_name;
  if (parts->host().empty())
    return site_error::no_server;
  if (!parts->port())
    return site_error::bad_port;
  return std::nullopt;
}
} // namespace detail

inline site::site(std::string_view address) {
  if (const auto wrong = detail::not_a_site(address))
    vtr::raise<vtr::invalid_argument>(*wrong);
  if (auto whole = normalize(without_fragment(address)))
    address_ = std::move(*whole);
}

inline std::string with_host(std::string_view address, std::string_view host) {
  auto parts = parse(address);
  if (!parts || parts->host().empty())
    detail::raise_no_address();
  const auto to = parse_authority(host);
  if (!to || to->host.empty() || to->has_userinfo || (!to->port.empty() && !to->port_number()))
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  parts->authority = host;
  std::string out(parts->size(), '\0');
  (void)parts->write(out);
  return out;
}

inline std::string with_query(std::string_view address, std::span<const parameter> parameters) {
  const auto parts = parse(address);
  if (!parts)
    detail::raise_no_address();
  std::string out = detail::up_to_path(*parts);
  char before = '?';
  for (const query_param old : query_params(parts->query)) {
    bool replaced = false;
    for (const parameter& set : parameters)
      replaced = replaced || decodes_to(old.name, set.name, plus::space);
    if (replaced)
      continue;
    (out += before) += old.name;
    if (old.has_value)
      (out += '=') += old.value;
    before = '&';
  }
  for (const parameter& set : parameters) {
    out += before;
    detail::append_encoded(out, set.name);
    out += '=';
    detail::append_encoded(out, set.value);
    before = '&';
  }
  if (parts->has_fragment)
    (out += '#') += parts->fragment;
  return out;
}

inline std::string with_path(std::string_view address, std::span<const std::string_view> names) {
  const auto parts = parse(address);
  if (!parts)
    detail::raise_no_address();
  std::string out = detail::up_to_path(*parts);
  // Behind a host a path begins with '/'; a path that is only names begins with the first.
  bool divided = parts->path.ends_with('/') || (parts->path.empty() && !parts->has_authority);
  for (const std::string_view name : names) {
    if (name.empty() || name == "." || name == "..")
      vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
    if (!divided)
      out += '/';
    detail::append_encoded(out, name);
    divided = false;
  }
  if (parts->has_query)
    (out += '?') += parts->query;
  if (parts->has_fragment)
    (out += '#') += parts->fragment;
  return out;
}

inline std::optional<std::string> form::text(std::string_view name) const {
  const auto found = find(name);
  return found ? decode(found->value, plus::space) : std::nullopt;
}

namespace detail {

// The bytes of `link` before `offset`, without what may be a name and password: from the start
// of its authority, or of the link when it has none, to its last '@'. What a person took for a
// password can hold a '/', a '?' or an '@' itself, so that no parser finds its end.
inline std::string shown_before(std::string_view link, std::size_t offset) {
  constexpr std::size_t most = 40;
  std::string out;
  std::size_t from = 0;
  if (const std::size_t at = link.rfind('@'); at != std::string_view::npos) {
    const std::size_t slashes = link.find("//");
    const std::size_t delim = link.find_first_of(":/?#");
    const bool has_authority = slashes != std::string_view::npos && slashes < at &&
                               (slashes == 0 || (delim + 1 == slashes && link[delim] == ':'));
    out = link.substr(0, has_authority ? slashes + 2 : 0);
    if (offset < out.size()) {
      out.resize(offset);
      from = offset;
    } else {
      out += offset > at ? "***@" : "***";
      from = offset > at ? at + 1 : offset;
    }
  }
  out += link.substr(from, offset - from);
  if (out.size() > most)
    out = "..." + out.substr(out.size() - most);
  return out;
}

} // namespace detail

[[gnu::cold]] inline std::string explain(std::string_view link) {
  const auto wrong = find_mistake(link);
  if (!wrong)
    return "nothing";
  std::string out = describe(wrong->what);
  const std::size_t at = link.rfind('@');
  const bool may_be_secret = at != std::string_view::npos && wrong->offset <= at;
  if (wrong->what == fault::character && !may_be_secret) {
    const auto byte = static_cast<unsigned char>(link[wrong->offset]);
    if (byte == ' ')
      out = "a space";
    else if (byte == '\t')
      out = "a tab";
    else if (byte == '\n' || byte == '\r')
      out = "a line break";
    else if (byte < 0x20 || byte == 0x7f)
      out = "a control character";
    else if (byte >= 0x80)
      out = "a letter outside ASCII";
    else
      out = std::string("a ") + static_cast<char>(byte);
  }
  const std::string before = detail::shown_before(link, wrong->offset);
  return before.empty() ? out + " at the start" : out + " after " + before;
}

} // namespace vtr::uri
