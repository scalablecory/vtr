// Fuzzes what a stranger sends to a server with web::password, and the file with its password.
// The first byte says what the rest is:
//   0: the body of a form.
//   1: the fields of a head, one a line: "C" and the text of a Cookie, or "A" and that of an
//      Authorization.
//   2: the file.
//   3: a request, one a line: method, target, host, Accept, Cookie, Authorization, the size of the
//      pieces in which its body comes; and then the body. It goes to the guard before a program.
//   5, 7: as 1 and 3, for a server over https.
// Nobody is let in by a body or an Authorization that does not hold the password, nor by a Cookie
// that does not hold the server's, as a second reading of them finds it, written here in the
// plainest way. Who has the password in a form is let in; that every good head is, the test shows.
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
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/handler.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/web/detail/guarded.hpp>
#include <vtr/web/detail/serving.hpp>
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

struct one_door : sign_in {
  explicit one_door(bool over_https) {
    password.take_file(std::as_bytes(std::span(the_password)));
    make_cookie(8080, over_https);
  }
};
const sign_in& door(bool over_https = false) {
  static const one_door open(false), secret(true);
  return over_https ? secret : open;
}
std::string cookie_of(const sign_in& who) {
  const std::string_view all = who.answer({}, given::nothing, given::right, "/").cookie;
  return std::string(all.substr(0, all.find(';')));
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

given look_at_form(std::string_view body) {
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
  return found;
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

void look_at_head(std::string_view text, bool over_https) {
  std::vector<http::field> fields;
  bool may = false; // somebody could be let in for one of these fields
  const std::string cookie = cookie_of(door(over_https));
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
  if (door(over_https).in_head(head) == given::right)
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

// The program's side, which nobody comes to in `stream`.
struct program {
  [[maybe_unused]] static constexpr bool pulls_body = false;
  using prepared_heads = void;
  void operator()(const http::request&, http::response&) {}
};
// A body in pieces, each a copy of its own that is gone with the next.
struct pieces {
  std::string_view rest;
  std::size_t most;
  std::unique_ptr<char[]> now{};
  task<io::result<std::span<const std::byte>>> read() {
    const std::string_view one = rest.substr(0, most);
    rest.remove_prefix(one.size());
    now.reset(new char[one.size()]);
    std::ranges::copy(one, now.get());
    co_return std::as_bytes(std::span<const char>(now.get(), one.size()));
  }
};
struct sent {
  std::uint16_t status = 200;
  std::string_view content_type;
  std::string location, cookie, body;
  bool finished = false;
  bool add_field(std::string_view name, std::string_view value) {
    require(std::ranges::none_of(value, [](char c) { return c == '\r' || c == '\n' || c == 0; }));
    if (name == "Location")
      location = value;
    if (name == "Set-Cookie")
      cookie = value;
    return true;
  }
  task<bool> write(std::string_view text) {
    require(!text.empty()); // it would end the answer
    body += text;
    co_return true;
  }
  task<bool> finish() {
    finished = true;
    co_return true;
  }
};

void look_at_request(std::string_view text, bool over_https) {
  std::array<std::string_view, 7> lines;
  for (std::string_view& line : lines) {
    line = text.substr(0, text.find('\n'));
    text.remove_prefix(std::min(line.size() + 1, text.size()));
  }
  const auto& [method, target, host, accept, cookie, authorization, size] = lines;
  const http::field fields[] = {
      {"Accept", accept}, {"Cookie", cookie}, {"Authorization", authorization}};
  http::request_head head;
  head.method = method;
  head.target = target;
  head.host = host;
  head.fields = fields;
  head.field_count = 3;

  const sign_in& who = door(over_https);
  const given in_head = who.in_head(head);
  const bool is_form = method == "POST" && target == "/?vtr-password-form-8d2f41c6";
  web::detail::serving all(web::limits{}, web::times{}, nullptr);
  web::detail::visit of(all);
  program inner;
  int wrong = 0;
  const auto counts = [&wrong] noexcept { ++wrong; };
  web::detail::guarded_handler<program, decltype(counts)> guard(inner, of, who, counts);
  require(guard.streams(head) == (is_form || in_head != given::right));
  if (!guard.streams(head))
    return;
  pieces body{.rest = text, .most = size.empty() ? 1 : std::size_t{1} << (size[0] & 15)};
  sent out;
  bool ended = false;
  const auto answers = [](auto& by, const http::request_head& it, pieces& from, sent& to,
                          bool& done) -> task<void> {
    co_await by.stream(it, from, to);
    done = true;
  };
  start(answers(guard, head, body, out, ended));
  require(ended && out.finished && all.running == 0);
  if (of.refuses(head) != nullptr) {
    require(out.status == 421 && out.cookie.empty() && out.location.empty() && wrong == 0);
    return;
  }
  // A form that is longer than the page's says nothing.
  const given in_form =
      is_form && text.size() <= sign_in::most_form ? look_at_form(text) : given::nothing;
  require(out.cookie.empty() == (in_form != given::right));
  if (in_form == given::right || in_head == given::right) {
    require(out.status == 303 && wrong == 0 && out.body.empty() && out.location.starts_with('/'));
    // Never another server's address, nor a second field.
    require(out.location.size() < 2 || (out.location[1] != '/' && out.location[1] != '\\'));
    require(std::ranges::all_of(out.location, [](char c) { return c > ' ' && c < 0x7f; }));
    return;
  }
  require(out.status == 403 && out.location.empty());
  require(wrong == (in_head == given::wrong || in_form == given::wrong ? 1 : 0));
  // Of what the stranger sent only the host and the address are shown, and they make no element.
  if (out.content_type.starts_with("text/html")) {
    // One that leads elsewhere says so.
    http::request_head tame;
    tame.method = method;
    tame.target = is_form ? target : sign_in::wanted_by(head) == target ? "/" : "*";
    tame.fields = fields;
    tame.field_count = 1;
    auto page = who.answer(tame, in_head, in_form, "/");
    std::string expected;
    for (std::string_view piece = page.next(); !piece.empty(); piece = page.next())
      expected += piece;
    for (const char c : {'<', '>', '\'', '"'})
      require(std::ranges::count(out.body, c) == std::ranges::count(expected, c));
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
  const bool over_https = (data[0] & 4) != 0;
  switch (data[0] % 4) {
  case 0:
    (void)look_at_form(text);
    break;
  case 1:
    look_at_head(text, over_https);
    break;
  case 2:
    look_at_file(std::as_bytes(std::span(text)));
    break;
  default:
    look_at_request(text, over_https);
  }
  return 0;
}
