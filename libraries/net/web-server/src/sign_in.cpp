// How a request says the server's password, and the page that asks for it.
#include <vtr/web/detail/sign_in.hpp>

#include <algorithm>
#include <span>
#include <vtr/charconv/integer.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/web/detail/wiped.hpp>

namespace vtr::web::detail {

namespace {

// Room for a password as somebody types it, with whatever stands between its characters.
constexpr std::size_t most_typed = 64;
using typed_text = std::array<char, most_typed>;

std::string_view trimmed(std::string_view text) noexcept {
  while (text.starts_with(' ') || text.starts_with('\t'))
    text.remove_prefix(1);
  while (text.ends_with(' ') || text.ends_with('\t'))
    text.remove_suffix(1);
  return text;
}

int base64_value(char c) noexcept {
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  return c == '+' ? 62 : c == '/' ? 63 : -1;
}

// What stands behind the first colon of "name:password" in base64 (RFC 4648 4), into `out`. Its
// size, or `none` when it is no such text, or too long for a password.
constexpr std::size_t none = ~std::size_t{0};
std::size_t password_of_pair(std::string_view encoded, typed_text& out) noexcept {
  if (encoded.size() % 4 != 0)
    return none;
  std::size_t pads = 0;
  while (pads < 2 && encoded.ends_with('=')) {
    encoded.remove_suffix(1);
    ++pads;
  }
  unsigned held = 0, bits = 0;
  bool in_password = false;
  std::size_t size = 0;
  for (const char c : encoded) {
    const int value = base64_value(c);
    if (value < 0)
      return none;
    held = held << 6 | static_cast<unsigned>(value);
    bits += 6;
    if (bits < 8)
      continue;
    bits -= 8;
    const char byte = static_cast<char>(held >> bits & 0xff);
    held &= (1u << bits) - 1;
    if (!in_password) {
      in_password = byte == ':'; // a name has none (RFC 7617 2)
      continue;
    }
    if (size == out.size())
      return none;
    out[size++] = byte;
  }
  return in_password && held == 0 ? size : none;
}

// Whether `media` stands in a field Accept or Content-Type, whatever its parameters.
bool names_media(std::string_view field, std::string_view media) noexcept {
  while (!field.empty()) {
    const std::size_t comma = std::min(field.find(','), field.size());
    const std::string_view one = field.substr(0, comma);
    if (http::iequal(trimmed(one.substr(0, one.find(';'))), media))
      return true;
    field.remove_prefix(std::min(comma + 1, field.size()));
  }
  return false;
}

// The value of the first field with this name in the body of a form, still escaped.
std::optional<std::string_view> field_of(std::string_view body, std::string_view name) noexcept {
  while (!body.empty()) {
    const std::size_t end = std::min(body.find('&'), body.size());
    const std::string_view one = body.substr(0, end);
    body.remove_prefix(std::min(end + 1, body.size()));
    const std::size_t equals = std::min(one.find('='), one.size());
    if (uri::decodes_to(one.substr(0, equals), name, uri::plus::space))
      return one.substr(std::min(equals + 1, one.size()));
  }
  return std::nullopt;
}

// The host of the request, when it is plain enough to stand in the page as it is: a name or an
// address, without the port.
std::string_view shown_host(std::string_view host) noexcept {
  constexpr std::size_t longest = 64;
  if (const std::size_t colon = host.rfind(':');
      colon != std::string_view::npos && host.find(']', colon) == std::string_view::npos)
    host = host.substr(0, colon);
  const bool plain = std::ranges::all_of(host, [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           std::string_view("-._[]:").contains(c);
  });
  return plain && !host.empty() && host.size() <= longest ? host : "This server";
}

constexpr std::string_view page_begins =
    "<!doctype html><html lang=en><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Password</title>"
    "<style>:root{color-scheme:light dark}body{margin:0;min-height:100vh;display:grid;"
    "place-items:center;font:18px/1.5 system-ui,sans-serif;background:light-dark(#f4f1ea,#1b1a17);"
    "color:light-dark(#2a2722,#ece7dc)}main{width:min(20rem,86vw)}"
    "h1{font-size:1.5rem;line-height:1.25;margin:0;overflow-wrap:anywhere}"
    "p{margin:.6rem 0 1.4rem}label{display:block;font-weight:600}"
    "input,button{box-sizing:border-box;width:100%;font:inherit;padding:.7rem;margin:.4rem 0 1rem;"
    "border-radius:.5rem;border:1px solid #8a8375}"
    "button{background:light-dark(#8a4b00,#f0b45a);color:light-dark(#fff,#1b1a17);border:0;"
    "font-weight:600}.wrong{color:light-dark(#a01c1c,#ff9c8f)}</style><main><h1>";
constexpr std::string_view page_asks = " asks for its password</h1>";
constexpr std::string_view page_says_in_file =
    "<p>Whoever set it up has it: the program showed it at its first start, and keeps it in a "
    "file.</p>";
constexpr std::string_view page_says_shown =
    "<p>Whoever set it up has it: the program shows it each time it starts.</p>";
constexpr std::string_view page_says_wrong =
    "<p class=wrong role=alert>That is not the password. Capitals or small letters are the same, "
    "and the hyphens may be left out.</p>";
constexpr std::string_view page_leads_away =
    "<p>It leads to the first page here, and not to the address that you opened.</p>";
// Its action is sign_in::form_target.
constexpr std::string_view page_form =
    "<form method=post action='/?vtr-password-form-8d2f41c6'><input type=hidden name=to value='";
static_assert(page_form.contains(sign_in::form_target));
// A browser that keeps passwords wants a name for each.
constexpr std::string_view page_ends =
    "'><input name=name value=owner autocomplete=username hidden>"
    "<label for=p>Password</label><input id=p name=password type=password required autofocus "
    "autocomplete=current-password><button>Open</button></form></main></html>\n";

constexpr std::string_view text_says_in_file =
    "This server asks for its password, which the program showed at its first start, and keeps\n"
    "in a file.\n";
constexpr std::string_view text_says_shown =
    "This server asks for its password, which the program shows each time it starts.\n";
constexpr std::string_view text_says_wrong = "That is not the password.\n";
constexpr std::string_view text_says_how =
    "A program sends it with each request, as curl does with: -u :PASSWORD\n";

} // namespace

sign_in::~sign_in() { crypto::wipe_object(cookie_); }

void sign_in::make_cookie(std::uint16_t port, bool over_https) noexcept {
  std::size_t at = 0;
  const auto add = [&](std::string_view text) {
    std::ranges::copy(text, cookie_.begin() + static_cast<std::ptrdiff_t>(at));
    at += text.size();
  };
  // A browser sends the cookies of a host to all its ports (RFC 6265 8.5), so the name has the
  // port. With the prefix it takes one from this host alone, and over https.
  add(over_https ? secret_cookie_prefix : cookie_prefix);
  char digits[charconv::max_integer_chars<std::uint64_t>];
  add({digits, charconv::format_integer(std::uint64_t{port}, digits)});
  name_size_ = at;
  add("=");
  // The same after a restart. Who has it can try passwords on it, without the server: of 60
  // random bits, for years. What was seen over http opens nothing over https.
  const std::string_view purpose =
      over_https ? "vtr web password cookie 1 https" : "vtr web password cookie 1 http";
  wiped<crypto::hmac<crypto::sha256>::tag> tag;
  tag.value = crypto::hmac<crypto::sha256>::mac(
      std::as_bytes(std::span(password.to_keep().characters)), std::as_bytes(std::span(purpose)));
  for (const std::byte b : tag.value) {
    const auto two = std::to_integer<unsigned>(b);
    const char hex[] = {"0123456789abcdef"[two >> 4], "0123456789abcdef"[two & 15]};
    add({hex, 2});
  }
  value_size_ = at - name_size_ - 1;
  // 400 days, the longest that browsers keep one. Lax: a link on another website leads here
  // signed in, and nothing else that such a page sends does.
  add(cookie_rules);
  if (over_https)
    add(secret_cookie_rule);
  cookie_size_ = at;
}

bool sign_in::has_cookie(std::string_view field) const noexcept {
  const std::string_view all(cookie_.data(), cookie_size_);
  const std::string_view name = all.substr(0, name_size_);
  if (name.empty())
    return false;
  const std::string_view value = all.substr(name_size_ + 1, value_size_);
  while (!field.empty()) {
    const std::size_t end = std::min(field.find(';'), field.size());
    const std::string_view one = trimmed(field.substr(0, end));
    field.remove_prefix(std::min(end + 1, field.size()));
    const std::size_t equals = one.find('=');
    if (equals != std::string_view::npos && one.substr(0, equals) == name &&
        crypto::equal(std::as_bytes(std::span(one.substr(equals + 1))),
                      std::as_bytes(std::span(value))))
      return true;
  }
  return false;
}

given sign_in::in_authorization(std::string_view field) const noexcept {
  constexpr std::string_view scheme = "Basic";
  field = trimmed(field);
  const std::size_t space = field.find(' ');
  if (!http::iequal(field.substr(0, space), scheme))
    return given::nothing; // the program's own, perhaps
  if (space == std::string_view::npos)
    return given::wrong;
  wiped<typed_text> typed;
  const std::size_t size = password_of_pair(trimmed(field.substr(space)), typed.value);
  return size != none && password.is({typed.value.data(), size}) ? given::right : given::wrong;
}

given sign_in::in_head(const http::request_head& head) const noexcept {
  given all = given::nothing;
  unsigned times = 0;
  for (const http::field& each : head.all_fields()) {
    if (http::iequal(each.name, "Cookie") && has_cookie(each.value))
      return given::right;
    if (http::iequal(each.name, "Authorization")) {
      all = in_authorization(each.value);
      ++times;
    }
  }
  return times > 1 ? given::wrong : all; // it is one field (RFC 9110 11.6.2)
}

given sign_in::in_form(std::string_view body) const noexcept {
  const auto value = field_of(body, "password");
  if (!value)
    return given::nothing;
  wiped<std::array<char, 3 * most_typed>> typed; // each character may be escaped
  if (value->size() > typed.value.size())
    return given::wrong;
  const auto size = uri::decode_into(*value, typed.value, uri::plus::space);
  return size && password.is({typed.value.data(), *size}) ? given::right : given::wrong;
}

std::string_view sign_in::wanted_by(const http::request_head& head) noexcept {
  // What changes something may have an address that is no page to open. A form's own address is
  // one after a wrong password.
  const bool opens = head.method == "GET" || head.method == "HEAD";
  return opens && head.target != form_target && is_own_path(head.target) ? head.target : "/";
}
std::string_view sign_in::wanted_in(std::string_view body,
                                    std::span<char, most_own_path> room) noexcept {
  const auto value = field_of(body, "to");
  if (!value || uri::decoded_size(*value).value_or(room.size() + 1) > room.size())
    return "/";
  const auto size = uri::decode_into(*value, room, uri::plus::space);
  const std::string_view target(room.data(), size.value_or(0));
  return is_own_path(target) ? target : "/";
}

sign_in_answer sign_in::answer(const http::request_head& head, given from_head, given from_form,
                               std::string_view wanted) const noexcept {
  if (from_form == given::right || from_head == given::right)
    return {.status = 303,
            .type = "text/plain; charset=utf-8",
            .location = wanted,
            .cookie = from_form == given::right ? std::string_view(cookie_.data(), cookie_size_)
                                                : std::string_view(),
            .body = {}};
  const bool wrong = from_head == given::wrong || from_form == given::wrong;
  if (!names_media(head.find("Accept"), "text/html")) {
    const std::string_view where = is_in_file ? text_says_in_file : text_says_shown;
    return {.status = 403,
            .type = "text/plain; charset=utf-8",
            .location = {},
            .cookie = {},
            .body = {wrong ? text_says_wrong : where, text_says_how}};
  }
  const std::string_view where = is_in_file ? page_says_in_file : page_says_shown;
  // One that is too long, or that only takes a POST.
  const bool away = !is_form(head) && head.target != wanted;
  return {.status = 403,
          .type = "text/html; charset=utf-8",
          .location = {},
          .cookie = {},
          .body = {page_begins, shown_host(head.host), page_asks, wrong ? page_says_wrong : where,
                   away ? page_leads_away : std::string_view(), page_form, wanted, page_ends}};
}

std::string_view sign_in_answer::next() noexcept {
  const auto part = std::ranges::find_if(body, [](std::string_view one) { return !one.empty(); });
  if (part == body.end())
    return {};
  constexpr std::string_view special = "&<>\"'";
  const bool plain = part != body.begin() + quoted;
  const std::size_t size =
      plain ? part->size() : std::min(part->find_first_of(special), part->size());
  if (size == 0) {
    const char first = part->front();
    part->remove_prefix(1);
    constexpr std::string_view as_text[] = {"&amp;", "&lt;", "&gt;", "&quot;", "&#39;"};
    return as_text[special.find(first)];
  }
  const std::string_view piece = part->substr(0, size);
  part->remove_prefix(size);
  return piece;
}

bool is_own_path(std::string_view target) noexcept {
  // Browsers read a backslash as a slash, and leave out what stands below a space.
  return target.starts_with('/') && target.size() <= most_own_path &&
         std::ranges::all_of(target, [](char c) { return c > ' ' && c < 0x7f; }) &&
         (target.size() == 1 || (target[1] != '/' && target[1] != '\\'));
}

line password_line(const own_password& password, std::string_view path) noexcept {
  wiped<own_password::as_shown> text;
  text.value = password.shown();
  line out;
  out << "the password is " << std::string_view(text.value.data(), text.value.size());
  if (!path.empty())
    out << ". It stays in " << path.substr(0, most_of_a_path);
  return out;
}
line password_place_line(std::string_view path) noexcept {
  line out;
  out << "the password is in " << path.substr(0, most_of_a_path);
  return out;
}
line wrong_password_line(const std::optional<io::ipv6_address>& from, unsigned untold) noexcept {
  line out;
  out << "a wrong password came";
  if (!from)
    out << " in";
  else if (from->is_v4_mapped())
    out << " from " << io::text(from->v4()).c_str();
  else
    out << " from " << io::text(*from).c_str();
  if (untold != 0)
    out << " (and " << untold << " more before)";
  return out;
}

} // namespace vtr::web::detail
