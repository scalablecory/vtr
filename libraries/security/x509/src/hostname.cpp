#include <vtr/x509/hostname.hpp>

namespace vtr::x509 {

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool iequal(std::string_view a, std::string_view b) {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i]))
      return false;
  return true;
}

bool ldh(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
}

bool digit(char c) { return c >= '0' && c <= '9'; }

int hex_value(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  c = lower(c);
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

// Parses a dotted quad into out[0..4). Each part is read a digit at a time, not through
// `charconv`: it ends at the next '.', has one to three digits and no leading zero.
bool parse_ipv4(std::string_view s, std::byte* out) {
  for (int part = 0; part < 4; ++part) {
    if (part > 0) {
      if (s.empty() || s[0] != '.')
        return false;
      s.remove_prefix(1);
    }
    std::size_t n = 0;
    unsigned v = 0;
    while (n < s.size() && digit(s[n]) && n < 4) {
      v = v * 10 + static_cast<unsigned>(s[n] - '0');
      ++n;
    }
    if (n == 0 || n > 3 || v > 255 || (n > 1 && s[0] == '0'))
      return false;
    out[part] = static_cast<std::byte>(v);
    s.remove_prefix(n);
  }
  return s.empty();
}

bool parse_ipv6(std::string_view s, std::byte* out) {
  std::uint16_t groups[8] = {};
  int count = 0, gap = -1;
  if (s.starts_with("::")) {
    gap = 0;
    s.remove_prefix(2);
  } else if (s.starts_with(":")) {
    return false;
  }
  while (!s.empty()) {
    if (count == 8)
      return false;
    // A trailing dotted quad fills two groups.
    if (s.find('.') != std::string_view::npos && s.find(':') == std::string_view::npos) {
      if (count > 6)
        return false;
      std::byte v4[4];
      if (!parse_ipv4(s, v4))
        return false;
      groups[count++] = static_cast<std::uint16_t>((std::to_integer<unsigned>(v4[0]) << 8) |
                                                   std::to_integer<unsigned>(v4[1]));
      groups[count++] = static_cast<std::uint16_t>((std::to_integer<unsigned>(v4[2]) << 8) |
                                                   std::to_integer<unsigned>(v4[3]));
      s = {};
      break;
    }
    std::size_t n = 0;
    unsigned v = 0;
    while (n < s.size() && n < 5 && hex_value(s[n]) >= 0) {
      v = (v << 4) | static_cast<unsigned>(hex_value(s[n]));
      ++n;
    }
    if (n == 0 || n > 4)
      return false;
    groups[count++] = static_cast<std::uint16_t>(v);
    s.remove_prefix(n);
    if (s.empty())
      break;
    if (s[0] != ':')
      return false;
    s.remove_prefix(1);
    if (!s.empty() && s[0] == ':') {
      if (gap >= 0)
        return false; // a second "::"
      gap = count;
      s.remove_prefix(1);
    } else if (s.empty()) {
      return false; // a trailing single ':'
    }
  }
  if (gap < 0 ? count != 8 : count > 7)
    return false;
  std::uint16_t full[8] = {};
  if (gap < 0) {
    for (int i = 0; i < 8; ++i)
      full[i] = groups[i];
  } else {
    for (int i = 0; i < gap; ++i)
      full[i] = groups[i];
    const int tail = count - gap;
    for (int i = 0; i < tail; ++i)
      full[8 - tail + i] = groups[gap + i];
  }
  for (int i = 0; i < 8; ++i) {
    out[2 * i] = static_cast<std::byte>(full[i] >> 8);
    out[2 * i + 1] = static_cast<std::byte>(full[i] & 0xff);
  }
  return true;
}

// Labels of LDH syntax; `wildcard` allows a leftmost "*".
bool valid_labels(std::string_view name, bool wildcard) {
  if (name.empty() || name.size() > 253)
    return false;
  std::size_t start = 0;
  bool first = true;
  std::string_view last;
  while (true) {
    const std::size_t dot = name.find('.', start);
    const std::string_view label =
        name.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
    if (label.empty() || label.size() > 63)
      return false;
    if (!(first && wildcard && label == "*")) {
      if (label.front() == '-' || label.back() == '-')
        return false;
      for (char c : label)
        if (!ldh(c))
          return false;
    }
    last = label;
    first = false;
    if (dot == std::string_view::npos)
      break;
    start = dot + 1;
  }
  // The last label is not all digits: "127.0.0.1" is an address, not a name.
  for (char c : last)
    if (!digit(c))
      return true;
  return false;
}

} // namespace

bool valid_dns_name(std::string_view name, bool wildcard) {
  if (name == "*" && wildcard) // syntactically a wildcard; it matches nothing
    return true;
  return valid_labels(name, wildcard);
}

bool valid_dns_constraint(std::string_view name) {
  return name.empty() || valid_labels(name, false);
}

bool match_dns(std::string_view presented, std::string_view reference) {
  if (reference.empty() || presented.empty())
    return false;
  if (presented.starts_with("*.")) {
    const std::string_view rest = presented.substr(2);
    // At least two labels after the wildcard ("*.com" matches nothing).
    if (rest.find('.') == std::string_view::npos)
      return false;
    const std::size_t dot = reference.find('.');
    if (dot == 0 || dot == std::string_view::npos)
      return false;
    return iequal(reference.substr(dot + 1), rest);
  }
  return iequal(presented, reference);
}

std::size_t parse_ip(std::string_view text, std::span<std::byte, 16> out) {
  if (text.find(':') != std::string_view::npos)
    return parse_ipv6(text, out.data()) ? 16 : 0;
  return parse_ipv4(text, out.data()) ? 4 : 0;
}

result<reference_identity> reference_identity::from_host(std::string_view host) {
  reference_identity id;
  if (const auto n = parse_ip(host, id.ip_); n != 0) {
    id.kind_ = kind::ip;
    id.ip_len_ = static_cast<std::uint8_t>(n);
    return id;
  }
  if (host.ends_with('.'))
    host.remove_suffix(1);
  if (!valid_dns_name(host, false))
    return std::unexpected(error::bad_reference_identity);
  id.kind_ = kind::dns;
  for (std::size_t i = 0; i < host.size(); ++i) // valid: at most max_dns_length
    id.dns_[i] = host[i];
  id.dns_len_ = static_cast<std::uint8_t>(host.size());
  return id;
}

result<reference_identity> reference_identity::from_ip(bytes address) {
  if (address.size() != 4 && address.size() != 16)
    return std::unexpected(error::bad_reference_identity);
  reference_identity id;
  id.kind_ = kind::ip;
  id.ip_len_ = static_cast<std::uint8_t>(address.size());
  for (std::size_t i = 0; i < address.size(); ++i)
    id.ip_[i] = address[i];
  return id;
}

result<void> match_host(const certificate& leaf, const reference_identity& id) {
  if (id.type() == reference_identity::kind::none)
    return {};
  bool found = false;
  for_each_name(leaf.san, [&](const general_name& n) {
    if (id.type() == reference_identity::kind::dns && n.type == name_type::dns_name)
      found = match_dns(der::as_chars(n.value), id.dns());
    else if (id.type() == reference_identity::kind::ip && n.type == name_type::ip_address)
      found = der::equal(n.value, id.ip());
    return !found;
  });
  if (!found)
    return std::unexpected(error::host_mismatch);
  return {};
}

} // namespace vtr::x509
