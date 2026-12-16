#include <cstdint>
#include <cstring>
#include <new>
#include <vtr/allocators/arena.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/http/detail/scan.hpp>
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

// At most 19 digits, leading zeros included: every such text fits 64 bits, and a longer
// one is refused rather than read.
bool parse_decimal(std::string_view v, std::uint64_t& out) noexcept {
  if (v.size() > 19)
    return false;
  const auto value = charconv::to_integer<std::uint64_t>(v);
  if (value.has_value())
    out = *value;
  return value.has_value();
}

// The field lines in `lines` (from the first field line to the end of the section): its
// line feeds, less the final empty line's when the section ends with it. Exact for a
// well-formed section; a stray LF only overcounts, which the parse then refuses. The count
// is a SIMD scan where the target has one: a byte loop here was most of a large head's
// parse. Out of line, so its four callers share one copy of the scan.
[[gnu::noinline]] std::size_t field_lines(std::string_view lines) noexcept {
  const std::size_t n = detail::count_lf(lines);
  const bool empty_last = lines == "\r\n" || lines.ends_with("\r\n\r\n");
  return empty_last ? n - 1 : n;
}

// One run of `lines` field entries from `arena`, in `out` (null for none). False when the
// message's `text_bytes` plus the entries would pass `budget`, the count its type, or the
// arena is full: the message is refused, never truncated.
bool take_entries(alloc::arena_ref arena, std::size_t lines, std::size_t text_bytes,
                  std::size_t budget, field*& out) noexcept {
  out = nullptr;
  if (lines > UINT16_MAX || text_bytes > budget ||
      lines > (budget - text_bytes) / field_entry_bytes)
    return false;
  if (lines == 0)
    return true;
  out = static_cast<field*>(arena.allocate(lines * sizeof(field), alignof(field)));
  return out != nullptr;
}

// Appends a field to a run that take_entries made room for.
void add_entry(field* run, std::uint16_t& count, field f) noexcept {
  ::new (run + count) field{f};
  ++count;
}

} // namespace

bool copy_fields(alloc::arena_ref arena, std::span<const field> fields,
                 std::span<const field>& out) noexcept {
  out = {};
  if (fields.empty())
    return true;
  std::size_t bytes = 0;
  for (const field& f : fields)
    bytes += f.name.size() + f.value.size();
  char* text = nullptr;
  if (bytes != 0 && (text = static_cast<char*>(arena.allocate(bytes, 1))) == nullptr)
    return false;
  auto* run = static_cast<field*>(arena.allocate(fields.size() * sizeof(field), alignof(field)));
  if (run == nullptr)
    return false;
  const auto put = [&](std::string_view s) {
    if (!s.empty())
      std::memcpy(text, s.data(), s.size());
    const std::string_view copy(text, s.size());
    text += s.size();
    return copy;
  };
  for (std::size_t i = 0; i < fields.size(); ++i) {
    const std::string_view name = put(fields[i].name);
    ::new (run + i) field{name, put(fields[i].value)};
  }
  out = {run, fields.size()};
  return true;
}

std::string_view request_head::find(std::string_view name) const noexcept {
  for (std::uint16_t i = 0; i < field_count; ++i)
    if (iequal(fields[i].name, name))
      return fields[i].value;
  return {};
}

head_state head_parser::feed(std::span<const char> data, const limits& lim, request_head& out,
                             alloc::arena_ref entries) noexcept {
  const head_state s = locate(data, lim);
  return s == head_state::complete ? parse(data, lim, out, entries) : s;
}

head_state head_parser::parse(std::span<const char> data, const limits& lim, request_head& out,
                              alloc::arena_ref entries) noexcept {
  return parse_head({data.data() + start_, end_ - start_}, lim, out, entries);
}

head_state head_parser::locate(std::span<const char> data, const limits& lim) noexcept {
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
  const std::size_t from = scanned_ > start_ + 3 ? scanned_ - 3 : start_;
  if (const std::size_t i = detail::find_head_end({data.data(), data.size()}, from);
      i != detail::not_found) {
    end_ = i + 4;
    if (end_ - start_ > lim.max_head)
      return too_large({data.data() + start_, end_ - start_}, lim);
    return head_state::complete;
  }
  scanned_ = data.size();
  if (scanned_ - start_ > lim.max_head)
    return too_large({data.data() + start_, scanned_ - start_}, lim);
  return head_state::incomplete;
}

// A head over the limit whose request line alone does not fit is a request-target longer
// than we parse: 414 (RFC 9112 3); otherwise the fields are too large: 431.
head_state head_parser::too_large(std::string_view head, const limits& lim) noexcept {
  const std::size_t line_end = detail::find_crlf(head, 0);
  if (line_end == detail::not_found || line_end >= lim.max_head)
    return fail(414, "request target too long");
  return fail(431, "request head too large");
}

namespace {
// RFC 9110 7.2: Host = uri-host [ ":" port ], uri-host a reg-name, IPv4 or IP literal.
// A table, as for tchar: the search through the punctuation per character was a tenth of
// the parse time (callgrind, 2026-12-09).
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

// request-line = method SP request-target SP HTTP-version
head_state head_parser::request_line(std::string_view line, request_head& out) noexcept {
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
  if (detail::invalid_target_char(out.target) != out.target.size())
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
  // HTTP-version is "HTTP/" DIGIT "." DIGIT (RFC 9112 2.3): one digit, checked above.
  out.version_minor = static_cast<std::uint8_t>(version[7] - '0');
  out.keep_alive = out.version_minor >= 1;
  return head_state::complete;
}

// The target against the method, once the Host field is known.
head_state head_parser::check_target(request_head& out) noexcept {
  // CONNECT takes authority-form, host and a port (RFC 9110 9.3.6: 400 for an empty or
  // invalid port).
  if (out.method == "CONNECT") {
    const auto colon = out.target.rfind(':');
    const std::string_view port =
        colon == std::string_view::npos ? std::string_view{} : out.target.substr(colon + 1);
    std::uint64_t p = 0;
    if (colon == 0 || port.empty() || port.size() > 5 || !parse_decimal(port, p) || p == 0 ||
        p > 65535 || !valid_host(out.target))
      return fail(400, "invalid CONNECT target");
  }
  // Absolute-form: the target's authority is the host; the Host field is ignored (RFC 9112
  // 3.2.2). Userinfo in it is an error (RFC 9110 4.2.4).
  if (const auto scheme = out.target.find("://");
      scheme != std::string_view::npos && out.target[0] != '/') {
    std::string_view authority = out.target.substr(scheme + 3);
    authority = authority.substr(0, authority.find_first_of("/?#"));
    if (authority.empty() || authority.find('@') != std::string_view::npos ||
        !valid_host(authority))
      return fail(400, "invalid request target");
    out.host = authority;
  }
  return head_state::complete;
}

head_state head_parser::parse_head(std::string_view head, const limits& lim, request_head& out,
                                   alloc::arena_ref entries) noexcept {
  out.clear();
  // Every line must end in CR LF; a CR or LF anywhere else is an error.
  const auto line_end = detail::find_crlf(head, 0);
  if (const head_state s = request_line(head.substr(0, line_end), out); s != head_state::complete)
    return s;
  bool have_length = false, have_te = false, chunked = false, after_chunked = false,
       te_other = false;
  unsigned hosts = 0;
  std::size_t pos = line_end + 2;
  field* run = nullptr;
  if (!take_entries(entries, field_lines(head.substr(pos)), head.size(), lim.max_head, run))
    return fail(431, "request header fields too large");
  out.fields = run;
  for (;;) {
    const auto e = detail::find_crlf(head, pos);
    if (e == detail::not_found)
      return fail(400, "malformed field line");
    if (e == pos)
      break; // empty line: end of head
    std::string_view fl = head.substr(pos, e - pos);
    pos = e + 2;
    if (fl[0] == ' ' || fl[0] == '\t')
      return fail(400, "obsolete line folding");
    // One pass validates the name and finds the colon.
    std::size_t colon = 0;
    while (colon < fl.size() && is_tchar(fl[colon]))
      ++colon;
    if (colon == fl.size() || colon == 0)
      return fail(400, "malformed field line");
    if (fl[colon] != ':')
      return fail(400, "invalid field name");
    const std::string_view name = fl.substr(0, colon);
    const std::string_view raw = fl.substr(colon + 1);
    // The rest of the head follows the value, so the scan may read past it.
    if (detail::invalid_value_char(raw, head.data() + head.size()) != raw.size())
      return fail(400, "invalid field value");
    const std::string_view value = trim_ows(raw);
    add_entry(run, out.field_count, {name, value});

    // Only names of the right length are compared.
    const std::size_t nl = name.size();
    if (nl != 4 && nl != 6 && nl != 10 && nl != 14 && nl != 17)
      continue;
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
          after_chunked = true; // anything after chunked, including a second chunked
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
  if (!valid_host(out.host))
    return fail(400, "invalid host");
  if (const head_state s = check_target(out); s != head_state::complete)
    return s;
  if (have_te) {
    if (out.version_minor == 0)
      return fail(400, "transfer-encoding in HTTP/1.0");
    if (have_length)
      return fail(400, "both transfer-encoding and content-length");
    // Chunked not final: the length cannot be determined (RFC 9112 6.3, MUST 400). Final
    // chunked after codings we do not implement: 501 (6.1).
    if (!chunked || after_chunked)
      return fail(te_other && !chunked ? 501 : 400, te_other && !chunked
                                                        ? "unsupported transfer coding"
                                                        : "chunked must be the final coding");
    if (te_other)
      return fail(501, "unsupported transfer coding");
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
  bool in_trailer = state_ == st::trailer_line || state_ == st::trailer_lf;
  auto note_trailer = [&] {
    if (!in_trailer) {
      in_trailer = true;
      r.trailer_from = in;
    }
  };
  while (in < buf.size() && state_ != st::done) {
    const char c = buf[in];
    switch (state_) {
    case st::size: {
      // chunk-size is HEXDIG, a byte at a time (`charconv` reads only whole decimal text).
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
        note_trailer();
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
      if (out != in) // the chunk lines before it were dropped: move the data down (out < in)
        std::memmove(buf.data() + out, buf.data() + in, n);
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
      // Trailer fields are consumed here but left in place (result::trailer_from and
      // trailer_size) for parse_trailers(); the section ends at an empty line.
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
  if (in_trailer)
    r.trailer_size = in - r.trailer_from;
  return r;
}

bool parse_trailers(std::string_view text, const limits& lim, request_head& head,
                    alloc::arena_ref entries, parse_error& err) noexcept {
  head.trailer_count = 0;
  field* run = nullptr;
  if (!take_entries(entries, field_lines(text), text.size(), lim.max_trailer, run)) {
    head.trailer_fields = nullptr;
    err = {431, "trailer section too large"};
    return false;
  }
  head.trailer_fields = run;
  std::size_t pos = 0;
  while (pos < text.size()) {
    const auto e = text.find("\r\n", pos);
    if (e == std::string_view::npos) {
      err = {400, "malformed trailer"};
      return false;
    }
    if (e == pos)
      break; // the final empty line
    const std::string_view fl = text.substr(pos, e - pos);
    pos = e + 2;
    const auto colon = fl.find(':');
    if (colon == std::string_view::npos || colon == 0 || fl[0] == ' ' || fl[0] == '\t') {
      err = {400, "malformed trailer"};
      return false;
    }
    const std::string_view name = fl.substr(0, colon);
    for (char c : name)
      if (!is_tchar(c)) {
        err = {400, "invalid trailer name"};
        return false;
      }
    const std::string_view raw = fl.substr(colon + 1);
    for (char c : raw)
      if (!is_field_value_char(static_cast<unsigned char>(c))) {
        err = {400, "invalid trailer value"};
        return false;
      }
    add_entry(run, head.trailer_count, {name, trim_ows(raw)});
  }
  return true;
}

std::string_view request_head::find_trailer(std::string_view name) const noexcept {
  for (const field& f : trailers())
    if (iequal(f.name, name))
      return f.value;
  return {};
}

// --- responses ----------------------------------------------------------------------------

std::string_view response_head::find(std::string_view name) const noexcept {
  for (std::uint16_t i = 0; i < field_count; ++i)
    if (iequal(fields[i].name, name))
      return fields[i].value;
  return {};
}

std::string_view response_head::find_trailer(std::string_view name) const noexcept {
  for (const field& f : trailers())
    if (iequal(f.name, name))
      return f.value;
  return {};
}

head_state response_parser::locate(std::span<const char> data, const limits& lim) noexcept {
  const std::size_t from = scanned_ > 3 ? scanned_ - 3 : 0;
  if (const std::size_t i = detail::find_head_end({data.data(), data.size()}, from);
      i != detail::not_found) {
    end_ = i + 4;
    if (end_ > lim.max_head)
      return fail("response head too large");
    return head_state::complete;
  }
  scanned_ = data.size();
  if (scanned_ > lim.max_head)
    return fail("response head too large");
  return head_state::incomplete;
}

head_state response_parser::feed(std::span<const char> data, const limits& lim, bool head_request,
                                 response_head& out, alloc::arena_ref entries) noexcept {
  if (const head_state s = locate(data, lim); s != head_state::complete)
    return s;
  return parse({data.data(), end_}, lim, head_request, out, entries);
}

namespace {
// Replaces each obs-fold after a field line (CR LF, then SP or HTAB) with two SP, so the
// continuation joins the field's value (RFC 9112 5.2), in the field lines from `pos` (the
// start of a line) to the empty line. A fold before the first field line is left for the
// parser to refuse.
void unfold_from(std::span<char> head, std::size_t pos) noexcept {
  const std::string_view h(head.data(), head.size());
  bool after_field = false;
  for (;;) {
    const auto e = detail::find_crlf(h, pos);
    if (e == detail::not_found || e == pos)
      return;
    if (head[pos] == ' ' || head[pos] == '\t') {
      if (after_field) {
        head[pos - 2] = ' ';
        head[pos - 1] = ' ';
      }
    } else {
      after_field = true;
    }
    pos = e + 2;
  }
}
// The head's field lines start after the status line.
void unfold(std::span<char> head) noexcept {
  const std::size_t pos = detail::find_crlf({head.data(), head.size()}, 0);
  if (pos != detail::not_found)
    unfold_from(head, pos + 2);
}
} // namespace

head_state response_parser::feed_unfolding(std::span<char> data, const limits& lim,
                                           bool head_request, response_head& out,
                                           alloc::arena_ref entries) noexcept {
  if (const head_state s = locate(data, lim); s != head_state::complete)
    return s;
  return parse_unfolding(data, lim, head_request, out, entries);
}

head_state response_parser::parse_unfolding(std::span<char> data, const limits& lim,
                                            bool head_request, response_head& out,
                                            alloc::arena_ref entries) noexcept {
  unfold(data.first(end_));
  return parse({data.data(), end_}, lim, head_request, out, entries);
}

head_state response_parser::parse(std::string_view head, const limits& lim, bool head_request,
                                  response_head& out, alloc::arena_ref entries) noexcept {
  out.clear();
  const auto line_end = detail::find_crlf(head, 0);
  const std::string_view line = head.substr(0, line_end);
  // status-line = HTTP-version SP status-code SP [ reason-phrase ]
  // (A line ending right after the code, without the SP, is accepted: the reason phrase
  // is ignorable and some servers leave out the space with it.)
  if (line.size() < 12 || !line.starts_with("HTTP/1.") || line[7] < '0' || line[7] > '9' ||
      line[8] != ' ' || (line.size() > 12 && line[12] != ' '))
    return fail("malformed status line");
  // The version's one minor DIGIT and status-code's exact 3DIGIT (RFC 9112 2.3, 4): fixed
  // positions in the line, read in place rather than through `charconv`, whose grammar
  // takes any number of digits.
  out.version_minor = static_cast<std::uint8_t>(line[7] - '0');
  std::uint16_t status = 0;
  for (std::size_t i = 9; i < 12; ++i) {
    if (line[i] < '0' || line[i] > '9')
      return fail("malformed status code");
    status = static_cast<std::uint16_t>(status * 10 + (line[i] - '0'));
  }
  if (status < 100)
    return fail("malformed status code");
  // RFC 9110 15: codes are 100 to 599; a client SHOULD process another as a 5xx. It is
  // reported as 500, so no caller takes an invalid code for success or for a 1xx.
  out.status = status > 599 ? 500 : status;
  out.reason = line.size() > 12 ? line.substr(13) : std::string_view{};
  if (detail::invalid_value_char(out.reason) != out.reason.size())
    return fail("invalid reason phrase");
  out.keep_alive = out.version_minor >= 1;

  bool have_length = false, have_te = false, chunked = false, after_chunked = false,
       te_other = false;
  std::size_t pos = line_end + 2;
  field* run = nullptr;
  if (!take_entries(entries, field_lines(head.substr(pos)), head.size(), lim.max_head, run))
    return fail("response header fields too large");
  out.fields = run;
  for (;;) {
    const auto e = detail::find_crlf(head, pos);
    if (e == detail::not_found)
      return fail("malformed field line");
    if (e == pos)
      break;
    const std::string_view fl = head.substr(pos, e - pos);
    pos = e + 2;
    if (fl[0] == ' ' || fl[0] == '\t')
      return fail("obsolete line folding");
    std::size_t colon = 0;
    while (colon < fl.size() && is_tchar(fl[colon]))
      ++colon;
    if (colon == fl.size() || colon == 0 || fl[colon] != ':')
      return fail("malformed field line");
    const std::string_view name = fl.substr(0, colon);
    const std::string_view raw = fl.substr(colon + 1);
    if (detail::invalid_value_char(raw, head.data() + head.size()) != raw.size())
      return fail("invalid field value");
    const std::string_view value = trim_ows(raw);
    add_entry(run, out.field_count, {name, value});
    if (iequal(name, "content-length")) {
      std::uint64_t n = 0;
      if (!parse_decimal(value, n))
        return fail("invalid content-length");
      if (have_length && n != out.content_length)
        return fail("conflicting content-length");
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
    } else if (iequal(name, "connection")) {
      each_list_item(value, [&](std::string_view opt) {
        if (iequal(opt, "close"))
          out.keep_alive = false;
        else if (iequal(opt, "keep-alive") && out.version_minor == 0)
          out.keep_alive = true;
      });
    }
  }
  // RFC 9112 6.3, in order. Interim responses and those to HEAD, 204 and 304 have no
  // content whatever their fields say (the fields still had to be well formed).
  if (head_request || out.interim() || status == 204 || status == 304) {
    out.body = response_framing::none;
    return head_state::complete;
  }
  if (have_te) {
    if (have_length) // could be read two ways: refused, not guessed (RFC 9112 6.3 item 3)
      return fail("both transfer-encoding and content-length");
    if (!chunked || after_chunked || te_other || out.version_minor == 0)
      return fail("unsupported transfer coding");
    out.body = response_framing::chunked;
  } else if (have_length) {
    if (out.content_length > lim.max_body)
      return fail("content too large");
    out.body = out.content_length ? response_framing::length : response_framing::none;
  } else {
    out.body = response_framing::until_close;
    out.keep_alive = false;
  }
  return head_state::complete;
}

bool parse_response_trailers(std::string_view text, const limits& lim, response_head& head,
                             alloc::arena_ref entries, parse_error& err) noexcept {
  head.trailer_count = 0;
  field* run = nullptr;
  if (!take_entries(entries, field_lines(text), text.size(), lim.max_trailer, run)) {
    head.trailer_fields = nullptr;
    err = {502, "trailer section too large"};
    return false;
  }
  head.trailer_fields = run;
  std::size_t pos = 0;
  while (pos < text.size()) {
    const auto e = text.find("\r\n", pos);
    if (e == std::string_view::npos) {
      err = {502, "malformed trailer"};
      return false;
    }
    if (e == pos)
      break;
    const std::string_view fl = text.substr(pos, e - pos);
    pos = e + 2;
    const auto colon = fl.find(':');
    if (colon == std::string_view::npos || colon == 0 || fl[0] == ' ' || fl[0] == '\t') {
      err = {502, "malformed trailer"};
      return false;
    }
    const std::string_view name = fl.substr(0, colon);
    for (char c : name)
      if (!is_tchar(c)) {
        err = {502, "invalid trailer name"};
        return false;
      }
    const std::string_view raw = fl.substr(colon + 1);
    for (char c : raw)
      if (!is_field_value_char(static_cast<unsigned char>(c))) {
        err = {502, "invalid trailer value"};
        return false;
      }
    add_entry(run, head.trailer_count, {name, trim_ows(raw)});
  }
  return true;
}

bool parse_response_trailers_unfolding(std::span<char> text, const limits& lim, response_head& head,
                                       alloc::arena_ref entries, parse_error& err) noexcept {
  unfold_from(text, 0);
  return parse_response_trailers({text.data(), text.size()}, lim, head, entries, err);
}

} // namespace vtr::http
