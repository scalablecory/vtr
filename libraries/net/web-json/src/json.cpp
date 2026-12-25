// The JSON binding's plain parts (vtr/web/json.hpp): the media type and content coding
// checks, the 400 problem, the 415 for a coded body, and the 500 for a result that could
// not be written.
#include <cstddef>
#include <string_view>
#include <vtr/web/json.hpp>

namespace vtr::web::json_detail {

namespace {

char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool equal_without_case(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i]))
      return false;
  return true;
}

// RFC 9110 5.6.3's optional whitespace, trimmed from both ends.
std::string_view trim(std::string_view s) noexcept {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
    s.remove_suffix(1);
  return s;
}

// The offset of the first ';' in `s` outside a quoted-string (RFC 9110 5.6.4: from '"' to
// '"', a '\' quoting the byte after it), or npos.
std::size_t next_semicolon(std::string_view s) noexcept {
  bool quoted = false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quoted) {
      if (c == '\\')
        ++i;
      else if (c == '"')
        quoted = false;
    } else if (c == '"') {
      quoted = true;
    } else if (c == ';') {
      return i;
    }
  }
  return std::string_view::npos;
}

// Whether a parameter value, a token or a quoted-string (its quoted pairs unquoted), is
// `want` without case (RFC 9110 5.6.6: the two forms are equivalent).
bool value_equals(std::string_view value, std::string_view want) noexcept {
  if (value.size() < 2 || value.front() != '"' || value.back() != '"')
    return equal_without_case(value, want);
  value = value.substr(1, value.size() - 2);
  std::size_t matched = 0;
  for (std::size_t i = 0; i < value.size(); ++i) {
    char c = value[i];
    if (c == '\\' && i + 1 < value.size())
      c = value[++i];
    if (matched == want.size() || lower(c) != lower(want[matched]))
      return false;
    ++matched;
  }
  return matched == want.size();
}

} // namespace

bool is_json_media_type(std::string_view content_type) noexcept {
  std::size_t semicolon = next_semicolon(content_type);
  const std::string_view type = trim(content_type.substr(0, semicolon));
  const std::size_t slash = type.find('/');
  if (slash == std::string_view::npos || slash == 0)
    return false;
  const std::string_view top = type.substr(0, slash), sub = type.substr(slash + 1);
  const bool json = (equal_without_case(top, "application") && equal_without_case(sub, "json")) ||
                    (sub.size() > 5 && equal_without_case(sub.substr(sub.size() - 5), "+json"));
  if (!json)
    return false;
  // Parameters (RFC 9110 5.6.6): only a charset is read, and it must be utf-8.
  while (semicolon != std::string_view::npos) {
    content_type.remove_prefix(semicolon + 1);
    semicolon = next_semicolon(content_type);
    const std::string_view param = trim(content_type.substr(0, semicolon));
    const std::size_t equals = param.find('=');
    if (equals == std::string_view::npos)
      continue; // RFC 9110 has no bare parameter; nothing here reads one
    if (!equal_without_case(trim(param.substr(0, equals)), "charset"))
      continue;
    if (!value_equals(trim(param.substr(equals + 1)), "utf-8"))
      return false;
  }
  return true;
}

bool has_content_coding(std::span<const http::field> fields) noexcept {
  for (const http::field& f : fields) {
    if (!equal_without_case(f.name, "content-encoding"))
      continue;
    std::string_view list = f.value;
    for (;;) { // RFC 9110 5.6.1: elements separated by commas, empty ones allowed
      const std::size_t comma = list.find(',');
      const std::string_view coding = trim(list.substr(0, comma));
      if (!coding.empty() && !equal_without_case(coding, "identity"))
        return true;
      if (comma == std::string_view::npos)
        break;
      list.remove_prefix(comma + 1);
    }
  }
  return false;
}

void write_coded(http::response& rs) noexcept {
  rs.clear_body();
  rs.status = 415;
  (void)rs.add_field("Accept-Encoding", "identity"); // a response with no room goes without
  (void)rs.write("Unsupported Media Type\n"); // a buffer too small for it leaves the body empty
}

namespace {
// The problem's body; `pointer` is null when it is not known.
void write_as_problem(http::response& rs, std::uint16_t status, std::string_view title,
                      std::string_view detail, const std::string_view* pointer) noexcept {
  rs.clear_body();
  rs.status = status;
  response_writer<1> out{response_sink{&rs}}; // the results' writer: one in the program
  out.begin_object();
  out.key("title");
  out.value(title);
  out.key("status");
  out.value(status);
  out.key("detail");
  out.value(detail);
  if (pointer != nullptr) {
    out.key("pointer");
    out.value(*pointer);
  }
  out.end_object();
  if (out.complete()) {
    rs.content_type = "application/problem+json";
    return;
  }
  // RFC 9457's body does not fit, or a check()'s text is not UTF-8: the status, with its phrase.
  rs.clear_body();
  (void)rs.write(title);
  (void)rs.write("\n");
}
} // namespace

void write_problem(http::response& rs, const vtr::json::read_failure& failure) noexcept {
  const std::string_view pointer = failure.pointer;
  write_as_problem(rs, 400, "Bad Request", vtr::json::describe(failure.code),
                   failure.pointer_lost ? nullptr : &pointer);
}

void write_unprocessable(http::response& rs, const problem& wrong) noexcept {
  write_as_problem(rs, 422, "Unprocessable Content", wrong.detail, &wrong.pointer);
}

void write_no_memory(http::response& rs) noexcept {
  rs.clear_body();
  rs.status = 503;
  (void)rs.write("Service Unavailable\n"); // a buffer too small for it leaves the body empty
}

void write_too_large(http::response& rs) noexcept {
  rs.clear_body();
  rs.status = 413;
  (void)rs.write("Content Too Large\n"); // a buffer too small for it leaves the body empty
}

void write_failed(http::response& rs) noexcept {
  rs.clear_body();
  rs.status = 500;
}

} // namespace vtr::web::json_detail
