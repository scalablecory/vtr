// Fuzzes the JSON binding with any bytes as a request body, and checks:
// - through a router, a POST of a described type answers 201 (read), 400 (refused, with an RFC 9457
//   body that itself reads back as a problem with status 400 and a pointer that starts with "/" or
//   is empty) or 413 (the arena's memory refused), and the arena is rewound after a refusal;
// - `json::read` of a type with every member kind, when it accepts the text, writes a text
//   that reads back to a value that writes the same text (integers, doubles, strings with
//   escapes and surrogate pairs, optionals, nesting and arrays round-trip);
// - a body with containers and spans answers 200, 400 or, from its check(), 422, and the
//   handler never sees one that the check refuses;
// - the media type and content coding checks read the bytes as a field value without
//   reading past them (quoted strings and their quoted pairs included).
// Nothing here throws: the binding's refusals are values.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/testing/ask.hpp>

namespace json = vtr::json;
namespace web = vtr::web;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

struct inner {
  std::int8_t small = 0;
  std::optional<double> ratio;
  static constexpr auto json = json::fields("small", &inner::small, "ratio", &inner::ratio);
};

struct rich {
  std::uint64_t id = 0;
  std::int32_t delta = 0;
  double value = 0;
  bool flag = false;
  std::string_view note;
  json::bounded<char, 24> name;
  std::optional<inner> child;
  json::bounded<inner, 4> children;
  json::bounded<std::int16_t, 8> numbers;
  static constexpr auto json =
      json::fields("id", &rich::id, "delta", &rich::delta, "value", &rich::value, "flag",
                   &rich::flag, "note", &rich::note, "name", &rich::name, "child", &rich::child,
                   "children", &rich::children, "numbers", &rich::numbers);
};

// The problem body as the binding writes it.
struct problem {
  json::bounded<char, 16> title;
  std::uint16_t status = 0;
  std::string_view detail;
  std::optional<std::string_view> pointer;
  static constexpr auto json =
      json::fields("title", &problem::title, "status", &problem::status, "detail", &problem::detail,
                   "pointer", &problem::pointer, json::refuse_unknown);
};

std::string_view take(const rich& r) { return r.flag ? "yes" : "no"; }
using api = web::routes<web::post<"/", take>>;

// A body with containers of its own and spans in the request's arena, which its check()
// refuses when they are not of one length.
struct both {
  std::vector<std::string> names;
  std::span<const inner> values;
  std::span<const std::string_view> notes;
  static constexpr auto json = json::members(json::at_most(4, json::or_default(&both::notes)));
  std::optional<web::problem> check() const noexcept {
    if (names.size() != values.size())
      return web::problem{"a name for each value", "/names"};
    return std::nullopt;
  }
};
std::string_view take_both(const both& b) {
  check(b.names.size() == b.values.size() && b.notes.size() <= 4); // else not called
  return b.names.empty() ? "no" : "yes";
}

// A store over an exact-size heap buffer.
struct store {
  explicit store(std::size_t room) : bytes(new char[room]), size(room) {}
  void* allocate(std::size_t n, std::size_t align) noexcept {
    (void)align;
    if (size - used < n)
      return nullptr;
    void* const at = bytes.get() + used;
    used += n;
    return at;
  }
  std::unique_ptr<char[]> bytes;
  std::size_t size;
  std::size_t used = 0;
};

// `value` written; `text_size` bounds its strings (each byte escapes to at most 6).
std::string written(const rich& value, std::size_t text_size) {
  std::vector<char> buf(6 * text_size + 8192);
  json::writer w{json::buffer_sink{std::span<char>(buf)}};
  json::write(w, value);
  check(w.complete()); // a value read has no NaN, and the buffer holds any of these
  return std::string(w.out().view());
}

void through_router(std::string_view text) {
  // Room for the problem with a pointer as long as the text, each byte escaped to six at
  // most: one that does not fit is answered without it.
  const auto buffer_size = static_cast<std::uint32_t>(2048 + 6 * text.size());
  std::vector<std::byte> memory(vtr::buffer_pool::memory_required(buffer_size, 1));
  vtr::buffer_pool pool(memory, buffer_size, 1);
  // Every allocation a block of its own, at most eight at once: a body that decodes more
  // strings than that is refused (413).
  vtr::alloc::testing::test_memory source;
  source.max_live = 8;
  const vtr::http::field type{"Content-Type", "application/json"};
  vtr::http::request_head head{};
  head.method = "POST";
  head.target = "/";
  head.fields = &type;
  head.field_count = 1;
  vtr::alloc::arena arena(source);
  const vtr::http::request rq(
      head,
      std::span<const std::byte>(reinterpret_cast<const std::byte*>(text.data()), text.size()),
      nullptr, arena);
  vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
  vtr::http::response rs(out);
  web::router<api> app;
  app(rq, rs);
  const auto bytes = out.bytes();
  const std::string body(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  if (rs.status == 400) {
    check(rs.content_type == "application/problem+json");
    store s(body.size() + 1);
    const auto p = json::read<problem>(body, s);
    check(p.has_value() && p->status == 400 && p->title.view() == "Bad Request");
    check(!p->pointer.has_value() || p->pointer->empty() || p->pointer->front() == '/');
    check(arena.used() == 0);
  } else if (rs.status == 413) {
    check(arena.used() == 0);
  } else {
    check(rs.status == 200 && (body == "yes" || body == "no"));
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  // The text on the heap at exactly its size, so ASan sees a read past its end.
  const std::vector<char> copy(data, data + size);
  const std::string_view text(copy.data(), copy.size());
  through_router(text);
  web::router<web::routes<web::post<"/", take_both>>> containers;
  const auto got = web::testing::ask(containers, "POST", "/", text);
  check(got.status == 200 || got.status == 400 || got.status == 422);
  check(got.status == 200 || got.content_type == "application/problem+json");
  // The same bytes as the Content-Type and Content-Encoding values the binding checks.
  (void)web::json_detail::is_json_media_type(text);
  const vtr::http::field coding{"Content-Encoding", text};
  (void)web::json_detail::has_content_coding(std::span<const vtr::http::field>(&coding, 1));
  store s(size + 1);
  const auto first = json::read<rich>(text, s);
  if (!first.has_value())
    return 0;
  const std::string once = written(*first, size);
  store again_store(once.size() + 1);
  const auto again = json::read<rich>(once, again_store);
  check(again.has_value());
  check(written(*again, size) == once);
  return 0;
}
