// Exceptions variant of head_parser::feed, parse and too_large: the body of
// libraries/net/http/src/parser.cpp (498d85e8) with each `return fail(s, why)` replaced
// by a throw. The helpers in its anonymous namespace are repeated here unchanged (they
// cannot fail). Built with the preset's flags plus -fexceptions.
#include "http_head_eh.hpp"

#include <cstring>
#include <vtr/http/detail/scan.hpp>

namespace vtr::http::eh_proto {
namespace {

// One out-of-line throw: each site passes two words and calls it, as the original passes
// two words to fail(). [[gnu::cold]] moves it away from the hot code.
[[noreturn, gnu::cold, gnu::noinline]] void fail(std::uint16_t status, const char* why) {
  throw bad_request{status, why};
}

std::string_view trim_ows(std::string_view v) noexcept {
  while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
    v.remove_prefix(1);
  while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
    v.remove_suffix(1);
  return v;
}

template <class F>
void each_list_item(std::string_view v, F&& fn) noexcept {
  while (!v.empty()) {
    const auto comma = v.find(',');
    fn(trim_ows(v.substr(0, comma)));
    if (comma == std::string_view::npos)
      break;
    v.remove_prefix(comma + 1);
  }
}

bool parse_decimal(std::string_view v, std::uint64_t& out) noexcept {
  if (v.empty() || v.size() > 19)
    return false;
  std::uint64_t n = 0;
  for (char c : v) {
    if (c < '0' || c > '9')
      return false;
    n = n * 10 + static_cast<std::uint64_t>(c - '0');
  }
  out = n;
  return true;
}

struct host_table {
  bool t[256];
  constexpr host_table() noexcept : t{} {
    for (int c = 0; c < 256; ++c)
      t[c] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    for (char c : std::string_view("-._~%!$&'()*+,;=:[]"))
      t[static_cast<unsigned char>(c)] = true;
  }
};
constexpr host_table host_chars{};
bool valid_host(std::string_view h) noexcept {
  for (char c : h)
    if (!host_chars.t[static_cast<unsigned char>(c)])
      return false;
  return true;
}

} // namespace

bool head_parser::feed(std::span<const char> data, const limits& lim, request_head& out) {
  while (start_ < data.size() && start_ == scanned_) {
    if (data.size() - start_ >= 2 && data[start_] == '\r' && data[start_ + 1] == '\n') {
      start_ += 2;
      scanned_ = start_;
      if (start_ > 8)
        fail(400, "leading empty lines");
      continue;
    }
    if (data[start_] == '\r' && data.size() - start_ < 2)
      return false;
    break;
  }
  const std::size_t from = scanned_ > start_ + 3 ? scanned_ - 3 : start_;
  if (const std::size_t i = detail::find_head_end({data.data(), data.size()}, from);
      i != detail::not_found) {
    end_ = i + 4;
    if (end_ - start_ > lim.max_head)
      too_large({data.data() + start_, end_ - start_}, lim);
    parse({data.data() + start_, end_ - start_}, lim, out);
    return true;
  }
  scanned_ = data.size();
  if (scanned_ - start_ > lim.max_head)
    too_large({data.data() + start_, scanned_ - start_}, lim);
  return false;
}

void head_parser::too_large(std::string_view head, const limits& lim) {
  const std::size_t line_end = detail::find_crlf(head, 0);
  if (line_end == detail::not_found || line_end >= lim.max_head)
    fail(414, "request target too long");
  fail(431, "request head too large");
}

void head_parser::parse(std::string_view head, const limits& lim, request_head& out) {
  out.clear();
  const auto line_end = detail::find_crlf(head, 0);
  std::string_view line = head.substr(0, line_end);
  const auto sp1 = line.find(' ');
  if (sp1 == std::string_view::npos || sp1 == 0)
    fail(400, "malformed request line");
  out.method = line.substr(0, sp1);
  for (char c : out.method)
    if (!is_tchar(c))
      fail(400, "invalid method");
  const auto sp2 = line.find(' ', sp1 + 1);
  if (sp2 == std::string_view::npos || sp2 == sp1 + 1)
    fail(400, "malformed request line");
  out.target = line.substr(sp1 + 1, sp2 - sp1 - 1);
  if (detail::invalid_target_char(out.target) != out.target.size())
    fail(400, "invalid request target");
  if (out.target[0] != '/' && !(out.target == "*" && out.method == "OPTIONS") &&
      !out.target.starts_with("http://") && !out.target.starts_with("https://") &&
      out.method != "CONNECT")
    fail(400, "invalid request target");
  const std::string_view version = line.substr(sp2 + 1);
  if (version.size() != 8 || !version.starts_with("HTTP/") || version[6] != '.' ||
      version[5] < '0' || version[5] > '9' || version[7] < '0' || version[7] > '9')
    fail(400, "malformed HTTP version");
  if (version[5] != '1')
    fail(505, "unsupported HTTP version");
  out.version_minor = static_cast<std::uint8_t>(version[7] - '0');
  out.keep_alive = out.version_minor >= 1;

  bool have_length = false, have_te = false, chunked = false, after_chunked = false,
       te_other = false;
  unsigned hosts = 0;
  std::size_t pos = line_end + 2;
  for (;;) {
    const auto e = detail::find_crlf(head, pos);
    if (e == detail::not_found)
      fail(400, "malformed field line");
    if (e == pos)
      break;
    std::string_view fl = head.substr(pos, e - pos);
    pos = e + 2;
    if (fl[0] == ' ' || fl[0] == '\t')
      fail(400, "obsolete line folding");
    std::size_t colon = 0;
    while (colon < fl.size() && is_tchar(fl[colon]))
      ++colon;
    if (colon == fl.size() || colon == 0)
      fail(400, "malformed field line");
    if (fl[colon] != ':')
      fail(400, "invalid field name");
    const std::string_view name = fl.substr(0, colon);
    const std::string_view raw = fl.substr(colon + 1);
    if (detail::invalid_value_char(raw, head.data() + head.size()) != raw.size())
      fail(400, "invalid field value");
    const std::string_view value = trim_ows(raw);
    if (out.field_count >= lim.max_fields || out.field_count >= max_fields_storage)
      fail(431, "too many fields");
    out.fields[out.field_count++] = {name, value};

    const std::size_t nl = name.size();
    if (nl != 4 && nl != 6 && nl != 10 && nl != 14 && nl != 17)
      continue;
    if (iequal(name, "content-length")) {
      std::uint64_t n = 0;
      if (!parse_decimal(value, n))
        fail(400, "invalid content-length");
      if (have_length && n != out.content_length)
        fail(400, "conflicting content-length");
      have_length = true;
      out.content_length = n;
    } else if (iequal(name, "transfer-encoding")) {
      have_te = true;
      each_list_item(value, [&](std::string_view coding) {
        if (chunked)
          after_chunked = true;
        else if (iequal(coding, "chunked"))
          chunked = true;
        else if (!coding.empty())
          te_other = true;
      });
    } else if (iequal(name, "host")) {
      ++hosts;
      out.host = value;
    } else if (iequal(name, "connection")) {
      each_list_item(value, [&](std::string_view opt) {
        if (iequal(opt, "close"))
          out.keep_alive = false;
        else if (iequal(opt, "keep-alive") && out.version_minor == 0)
          out.keep_alive = true;
      });
    } else if (iequal(name, "expect")) {
      if (!iequal(value, "100-continue"))
        fail(417, "unsupported expectation");
      out.expect_continue = out.version_minor >= 1;
    }
  }
  if (out.version_minor >= 1 && hosts != 1)
    fail(400, hosts ? "multiple host fields" : "missing host");
  if (hosts > 1)
    fail(400, "multiple host fields");
  if (!valid_host(out.host))
    fail(400, "invalid host");
  if (out.method == "CONNECT") {
    const auto colon = out.target.rfind(':');
    const std::string_view port =
        colon == std::string_view::npos ? std::string_view{} : out.target.substr(colon + 1);
    std::uint64_t p = 0;
    if (colon == 0 || port.empty() || port.size() > 5 || !parse_decimal(port, p) || p == 0 ||
        p > 65535 || !valid_host(out.target))
      fail(400, "invalid CONNECT target");
  }
  if (const auto scheme = out.target.find("://");
      scheme != std::string_view::npos && out.target[0] != '/') {
    std::string_view authority = out.target.substr(scheme + 3);
    authority = authority.substr(0, authority.find_first_of("/?#"));
    if (authority.empty() || authority.find('@') != std::string_view::npos ||
        !valid_host(authority))
      fail(400, "invalid request target");
    out.host = authority;
  }
  if (have_te) {
    if (out.version_minor == 0)
      fail(400, "transfer-encoding in HTTP/1.0");
    if (have_length)
      fail(400, "both transfer-encoding and content-length");
    if (!chunked || after_chunked)
      fail(te_other && !chunked ? 501 : 400, te_other && !chunked
                                                 ? "unsupported transfer coding"
                                                 : "chunked must be the final coding");
    if (te_other)
      fail(501, "unsupported transfer coding");
    out.body = framing::chunked;
  } else if (have_length) {
    if (out.content_length > lim.max_body)
      fail(413, "content too large");
    out.body = out.content_length ? framing::length : framing::none;
  }
}

} // namespace vtr::http::eh_proto
