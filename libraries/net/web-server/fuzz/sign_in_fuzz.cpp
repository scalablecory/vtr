// Fuzzes what a stranger sends to a server with web::password, and the file with its password.
// The first byte says what the rest is:
//   0: the body of a form.
//   1: the fields of a head, one a line: "C" and the text of a Cookie, or "A" and that of an
//      Authorization.
//   2: the file.
//   3: a request that is answered, one a line: method, target, host, Accept.
// Nobody is let in whose text does not hold the password or the cookie, as a second reading of
// it finds them, written here in the plainest way; and who holds it is let in.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/web/detail/sign_in.hpp>
#include <vtr/web/password_error.hpp>

namespace {

using namespace vtr;
using web::detail::given;
using web::detail::own_password;
using web::detail::sign_in;

constexpr std::string_view the_password = "k7qm-x3fd-9tzp";

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

const sign_in& door() {
  static sign_in who;
  static const bool ready = [] {
    who.password.take_file(std::as_bytes(std::span(the_password)));
    who.make_cookie(8080, false);
    return true;
  }();
  (void)ready;
  return who;
}

// As somebody types it: capitals, hyphens and spaces do not count, and o, i and l are digits.
bool is_password(std::string_view typed) {
  std::string plain;
  for (char c : typed) {
    if (c == '-' || c == ' ')
      continue;
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c + 32);
    plain += c == 'o' ? '0' : c == 'i' || c == 'l' ? '1' : c;
  }
  return plain == "k7qmx3fd9tzp";
}

int hex(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  c = static_cast<char>(c | 32);
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
std::optional<std::string> decoded(std::string_view text) {
  std::string out;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '+') {
      out += ' ';
    } else if (text[i] != '%') {
      out += text[i];
    } else {
      if (i + 2 >= text.size() || hex(text[i + 1]) < 0 || hex(text[i + 2]) < 0)
        return std::nullopt;
      out += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
      i += 2;
    }
  }
  return out;
}

std::vector<std::string_view> split(std::string_view text, char at) {
  std::vector<std::string_view> parts;
  while (true) {
    const std::size_t end = text.find(at);
    parts.push_back(text.substr(0, end));
    if (end == std::string_view::npos)
      return parts;
    text.remove_prefix(end + 1);
  }
}

void look_at_form(std::string_view body) {
  bool there = false, right = false;
  for (const std::string_view one : split(body, '&')) {
    const std::size_t equals = std::min(one.find('='), one.size());
    if (there || decoded(one.substr(0, equals)) != "password")
      continue;
    there = true; // the first one counts
    const auto value = decoded(one.substr(std::min(equals + 1, one.size())));
    right = value && is_password(*value);
  }
  const given found = door().in_form(body);
  if (body.size() > sign_in::most_form)
    require(found != given::right || right); // the server gives it no such body
  else
    require(found == (right ? given::right : there ? given::wrong : given::nothing));
}

// What stands behind the first colon of the pair, by a reading that skips nothing.
std::optional<std::string> password_in(std::string_view text) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  while (text.ends_with('='))
    text.remove_suffix(1);
  std::string out;
  unsigned bits = 0, have = 0;
  for (const char c : text) {
    const std::size_t digit = digits.find(c);
    if (digit == std::string_view::npos)
      return std::nullopt;
    bits = (bits << 6 | static_cast<unsigned>(digit)) & 0xffff;
    have += 6;
    if (have >= 8) {
      have -= 8;
      out += static_cast<char>(bits >> have & 0xff);
    }
  }
  const std::size_t colon = out.find(':');
  if (colon == std::string::npos)
    return std::nullopt;
  return out.substr(colon + 1);
}

void look_at_head(std::string_view text) {
  std::vector<http::field> fields;
  bool may = false; // somebody could be let in for one of these fields
  const std::string cookie = [] {
    http::request_head head;
    const std::string_view all = door().answer(head, given::nothing, given::right).cookie;
    return std::string(all.substr(0, all.find(';')));
  }();
  for (const std::string_view line : split(text, '\n')) {
    const std::string_view value = line.substr(std::min<std::size_t>(1, line.size()));
    if (line.starts_with('C')) {
      fields.push_back({"Cookie", value});
      may |= value.find(cookie) != std::string_view::npos;
    } else if (line.starts_with('A')) {
      fields.push_back({"authorization", value});
      const std::size_t space = value.find_last_of(" \t", value.find_last_not_of(" \t"));
      const std::size_t from = space == std::string_view::npos ? 0 : space + 1;
      const std::string_view pair = value.substr(from, value.find_last_not_of(" \t") + 1 - from);
      const auto typed = password_in(pair);
      may |= typed && is_password(*typed);
    }
  }
  http::request_head head;
  head.fields = fields.data();
  head.field_count = static_cast<decltype(head.field_count)>(fields.size());
  if (door().in_head(head) == given::right)
    require(may);
}

void look_at_file(std::span<const std::byte> file) {
  own_password one;
  try {
    one.take_file(file);
  } catch (const malformed_data& e) {
    require(e.is(web::password_error::not_a_password));
    return;
  }
  std::array<std::byte, own_password::most_file> room;
  own_password again;
  again.take_file(one.to_file(room));
  const auto shown = one.shown();
  require(again.shown() == shown && one.is({shown.data(), shown.size()}));
}

void look_at_answer(std::string_view text) {
  auto lines = split(text, '\n');
  lines.resize(4);
  const http::field accept{"Accept", lines[3]};
  http::request_head head;
  head.method = lines[0];
  head.target = lines[1];
  head.host = lines[2];
  head.fields = &accept;
  head.field_count = 1;
  const auto in = door().answer(head, given::nothing, given::right);
  require(in.status == 303 && in.location.starts_with('/') && !in.cookie.empty());
  // Never another server's address, nor a second field.
  require(in.location.size() < 2 || (in.location[1] != '/' && in.location[1] != '\\'));
  require(std::ranges::all_of(in.location, [](char c) { return c > ' ' && c < 0x7f; }));
  for (const given how : {given::nothing, given::wrong}) {
    const auto out = door().answer(head, how, given::nothing);
    require(out.status == 403 && out.location.empty() && out.cookie.empty());
    // Of what the stranger sent only the host is shown, and it makes no element.
    if (out.type.starts_with("text/html"))
      require(out.body[1].find_first_of("<>&\"'") == std::string_view::npos);
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  // Of exactly its size, so that a read past its end is seen.
  const std::unique_ptr<char[]> copy(new char[size - 1]);
  std::copy(data + 1, data + size, copy.get());
  const std::string_view text(copy.get(), size - 1);
  switch (data[0] % 4) {
  case 0:
    look_at_form(text);
    break;
  case 1:
    look_at_head(text);
    break;
  case 2:
    look_at_file(std::as_bytes(std::span(text)));
    break;
  default:
    look_at_answer(text);
  }
  return 0;
}
