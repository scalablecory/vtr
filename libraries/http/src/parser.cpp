#include <vtr/http/parser.hpp>

namespace vtr::http {
namespace {

constexpr bool is_vchar_or_obs(unsigned char c) noexcept { return (c >= 0x21 && c != 0x7f); }
constexpr bool is_field_value_char(unsigned char c) noexcept {
  return c == ' ' || c == '\t' || is_vchar_or_obs(c);
}

std::string_view trim_ows(std::string_view v) noexcept {
  while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
    v.remove_prefix(1);
  while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
    v.remove_suffix(1);
  return v;
}

// Calls fn(token) for each comma-separated list element (empty elements skipped).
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

} // namespace

std::string_view request_head::find(std::string_view name) const noexcept {
  for (std::uint16_t i = 0; i < field_count; ++i)
    if (iequal(fields[i].name, name))
      return fields[i].value;
  return {};
}

head_state head_parser::feed(std::span<const char> data, const limits& lim,
                             request_head& out) noexcept {
  // RFC 9112 2.2: ignore at least one empty line before the request line.
  while (start_ < data.size() && start_ == scanned_) {
    if (data.size() - start_ >= 2 && data[start_] == '\r' && data[start_ + 1] == '\n') {
      start_ += 2;
      scanned_ = start_;
      if (start_ > 8)
        return fail(400, "leading empty lines");
      continue;
    }
    if (data[start_] == '\r' && data.size() - start_ < 2)
      return head_state::incomplete;
    break;
  }
  // Search for CR LF CR LF, resuming 3 bytes back so a split terminator is found.
  std::size_t i = scanned_ > start_ + 3 ? scanned_ - 3 : start_;
  for (; i + 3 < data.size(); ++i) {
    if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
      end_ = i + 4;
      if (end_ - start_ > lim.max_head)
        return fail(431, "request head too large");
      return parse({data.data() + start_, end_ - start_}, lim, out);
    }
  }
  scanned_ = data.size();
  if (scanned_ - start_ > lim.max_head)
    return fail(431, "request head too large");
  return head_state::incomplete;
}

head_state head_parser::parse(std::string_view head, const limits& lim,
                              request_head& out) noexcept {
  out = {};
  // Every line must end in CR LF; a CR or LF anywhere else is an error.
  const auto line_end = head.find("\r\n");
  std::string_view line = head.substr(0, line_end);
  // request-line = method SP request-target SP HTTP-version
  const auto sp1 = line.find(' ');
  if (sp1 == std::string_view::npos || sp1 == 0)
    return fail(400, "malformed request line");
  out.method = line.substr(0, sp1);
  for (char c : out.method)
    if (!is_tchar(c))
      return fail(400, "invalid method");
  const auto sp2 = line.find(' ', sp1 + 1);
  if (sp2 == std::string_view::npos || sp2 == sp1 + 1)
    return fail(400, "malformed request line");
  out.target = line.substr(sp1 + 1, sp2 - sp1 - 1);
  for (char c : out.target)
    if (!is_vchar_or_obs(static_cast<unsigned char>(c)) || static_cast<unsigned char>(c) >= 0x80)
      return fail(400, "invalid request target");
  if (out.target[0] != '/' && !(out.target == "*" && out.method == "OPTIONS") &&
      !out.target.starts_with("http://") && !out.target.starts_with("https://") &&
      out.method != "CONNECT")
    return fail(400, "invalid request target");
  const std::string_view version = line.substr(sp2 + 1);
  if (version.size() != 8 || !version.starts_with("HTTP/") || version[6] != '.' ||
      version[5] < '0' || version[5] > '9' || version[7] < '0' || version[7] > '9')
    return fail(400, "malformed HTTP version");
  if (version[5] != '1')
    return fail(505, "unsupported HTTP version");
  out.version_minor = static_cast<std::uint8_t>(version[7] - '0');
  out.keep_alive = out.version_minor >= 1;

  bool have_length = false, have_te = false, chunked = false, te_other = false;
  unsigned hosts = 0;
  std::size_t pos = line_end + 2;
  for (;;) {
    const auto e = head.find("\r\n", pos);
    if (e == std::string_view::npos)
      return fail(400, "malformed field line");
    if (e == pos)
      break; // empty line: end of head
    std::string_view fl = head.substr(pos, e - pos);
    pos = e + 2;
    if (fl[0] == ' ' || fl[0] == '\t')
      return fail(400, "obsolete line folding");
    const auto colon = fl.find(':');
    if (colon == std::string_view::npos || colon == 0)
      return fail(400, "malformed field line");
    const std::string_view name = fl.substr(0, colon);
    for (char c : name)
      if (!is_tchar(c))
        return fail(400, "invalid field name");
    const std::string_view raw = fl.substr(colon + 1);
    for (char c : raw)
      if (!is_field_value_char(static_cast<unsigned char>(c)))
        return fail(400, "invalid field value");
    const std::string_view value = trim_ows(raw);
    if (out.field_count >= lim.max_fields || out.field_count >= max_fields_storage)
      return fail(431, "too many fields");
    out.fields[out.field_count++] = {name, value};

    if (iequal(name, "content-length")) {
      std::uint64_t n = 0;
      if (!parse_decimal(value, n))
        return fail(400, "invalid content-length");
      if (have_length && n != out.content_length)
        return fail(400, "conflicting content-length");
      have_length = true;
      out.content_length = n;
    } else if (iequal(name, "transfer-encoding")) {
      have_te = true;
      each_list_item(value, [&](std::string_view coding) {
        if (chunked)
          te_other = true; // anything after chunked, including a second chunked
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
        return fail(417, "unsupported expectation");
      out.expect_continue = out.version_minor >= 1;
    }
  }
  if (out.version_minor >= 1 && hosts != 1)
    return fail(400, hosts ? "multiple host fields" : "missing host");
  if (hosts > 1)
    return fail(400, "multiple host fields");
  if (have_te) {
    if (out.version_minor == 0)
      return fail(400, "transfer-encoding in HTTP/1.0");
    if (have_length)
      return fail(400, "both transfer-encoding and content-length");
    if (!chunked && te_other)
      return fail(501, "unsupported transfer coding");
    if (te_other || !chunked)
      return fail(400, "chunked must be the final coding");
    out.body = framing::chunked;
  } else if (have_length) {
    if (out.content_length > lim.max_body)
      return fail(413, "content too large");
    out.body = out.content_length ? framing::length : framing::none;
  }
  return head_state::complete;
}

chunked_decoder::result chunked_decoder::feed(std::span<char> buf, const limits& lim) noexcept {
  result r;
  std::size_t in = 0, out = 0;
  auto failed = [&](std::uint16_t s, const char* why) {
    err_ = {s, why};
    r.failed = true;
    r.consumed = in;
    r.produced = out;
    return r;
  };
  while (in < buf.size() && state_ != st::done) {
    const char c = buf[in];
    switch (state_) {
    case st::size: {
      int v = -1;
      if (c >= '0' && c <= '9')
        v = c - '0';
      else if (c >= 'a' && c <= 'f')
        v = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F')
        v = c - 'A' + 10;
      if (v >= 0) {
        if (++digits_ > 15)
          return failed(400, "chunk size too long");
        remaining_ = remaining_ * 16 + static_cast<std::uint64_t>(v);
        ++in;
        break;
      }
      if (digits_ == 0)
        return failed(400, "missing chunk size");
      if (c == ';' || c == ' ' || c == '\t') {
        state_ = st::ext;
        ext_ = 0;
        ++in;
        break;
      }
      if (c != '\r')
        return failed(400, "invalid chunk size");
      state_ = st::size_lf;
      ++in;
      break;
    }
    case st::ext:
      if (c == '\r') {
        state_ = st::size_lf;
      } else if (c == '\n' || (static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7f) {
        return failed(400, "invalid chunk extension");
      } else if (++ext_ > lim.max_chunk_ext) {
        return failed(400, "chunk extension too long");
      }
      ++in;
      break;
    case st::size_lf:
      if (c != '\n')
        return failed(400, "bare CR in chunk line");
      ++in;
      digits_ = 0;
      if (remaining_ == 0) {
        state_ = st::trailer_line;
        line_ = 0;
        break;
      }
      if (remaining_ > lim.max_body || total_ + remaining_ > lim.max_body)
        return failed(413, "content too large");
      state_ = st::data;
      break;
    case st::data: {
      std::size_t n = buf.size() - in;
      if (n > remaining_)
        n = static_cast<std::size_t>(remaining_);
      for (std::size_t k = 0; k < n; ++k)
        buf[out + k] = buf[in + k]; // forward copy; out <= in
      in += n;
      out += n;
      remaining_ -= n;
      total_ += n;
      if (remaining_ == 0)
        state_ = st::data_cr;
      break;
    }
    case st::data_cr:
      if (c != '\r')
        return failed(400, "missing CRLF after chunk data");
      state_ = st::data_lf;
      ++in;
      break;
    case st::data_lf:
      if (c != '\n')
        return failed(400, "missing CRLF after chunk data");
      state_ = st::size;
      ++in;
      break;
    case st::trailer_line:
      // Trailer fields are consumed and discarded; the section ends at an empty line.
      if (++trailer_ > lim.max_trailer)
        return failed(431, "trailer section too large");
      if (c == '\r') {
        state_ = st::trailer_lf;
      } else if (c == '\n' || c == 0) {
        return failed(400, "invalid trailer");
      } else {
        ++line_;
      }
      ++in;
      break;
    case st::trailer_lf:
      if (c != '\n')
        return failed(400, "bare CR in trailer");
      ++in;
      if (line_ == 0) {
        state_ = st::done;
        break;
      }
      line_ = 0;
      state_ = st::trailer_line;
      break;
    case st::done:
      break;
    }
  }
  r.consumed = in;
  r.produced = out;
  r.done = state_ == st::done;
  return r;
}

std::string_view reason_phrase(std::uint16_t s) noexcept {
  switch (s) {
  case 100:
    return "Continue";
  case 200:
    return "OK";
  case 201:
    return "Created";
  case 204:
    return "No Content";
  case 301:
    return "Moved Permanently";
  case 304:
    return "Not Modified";
  case 400:
    return "Bad Request";
  case 404:
    return "Not Found";
  case 405:
    return "Method Not Allowed";
  case 408:
    return "Request Timeout";
  case 411:
    return "Length Required";
  case 413:
    return "Content Too Large";
  case 414:
    return "URI Too Long";
  case 417:
    return "Expectation Failed";
  case 431:
    return "Request Header Fields Too Large";
  case 500:
    return "Internal Server Error";
  case 501:
    return "Not Implemented";
  case 503:
    return "Service Unavailable";
  case 505:
    return "HTTP Version Not Supported";
  default:
    return "Status";
  }
}

} // namespace vtr::http
