// JSON in and out of a router (vtr/web/json.hpp): results written into the response
// buffer and on into further buffers past it (a 100 KiB array), spans as arrays, 201 with
// Location, a body parameter read, each refusal (415, 400 as an RFC 9457 problem with its
// JSON Pointer, 413) and its arena rewound, a result with no buffer left for it or a
// non-finite one as 500, and 507 from a full store.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace json = vtr::json;
using namespace std::literals;

namespace {

struct item {
  std::optional<std::uint32_t> id;
  json::bounded<char, 16> name;
  static constexpr auto json = json::fields("id", &item::id, "name", &item::name);
};

struct order {
  std::uint8_t count = 0;
  std::string_view note;
  json::bounded<item, 2> lines;
  static constexpr auto json = json::fields("count", &order::count, "note", &order::note, "lines",
                                            &order::lines, json::refuse_unknown);
};

struct store {
  item items[2] = {{0, "boot"}};
  std::uint32_t count = 1;
  json::bounded<char, 32> last_note; // a copy: the note lives only as long as the request
};

web::result<item, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}

std::span<const item> list(store& db) { return std::span<const item>(db.items, db.count); }

web::result<web::created_with<item>, web::insufficient_storage_t> add(store& db, item posted) {
  if (db.count == 2)
    return web::insufficient_storage();
  posted.id = db.count;
  db.items[db.count++] = posted;
  return web::created(posted, "/items/new");
}

// A body by const reference, on PUT, beside a capture.
web::result<item, web::not_found_t> replace(store& db, std::uint32_t id, const item& posted) {
  if (id >= db.count)
    return web::not_found();
  db.items[id] = posted;
  db.items[id].id = id;
  return db.items[id];
}

std::string_view take_order(store& db, const order& o) {
  (void)db.last_note.assign(o.note); // borrowed from the body, or decoded into the arena
  return o.lines.size() == 2 ? "two" : "other";
}

struct huge {
  json::bounded<char, 4096> text;
  static constexpr auto json = json::fields("text", &huge::text);
};
huge too_big() {
  huge h;
  h.text.resize(4096);
  for (char& c : h.text)
    c = 'x';
  return h;
}

struct measure {
  double value = 0;
  static constexpr auto json = json::fields("value", &measure::value);
};
measure not_finite() { return {std::numeric_limits<double>::quiet_NaN()}; }

enum class lamp { off, dim, bright };
constexpr auto json_names(lamp) {
  return json::names("off", lamp::off, "dim", lamp::dim, "bright", lamp::bright);
}
struct room {
  lamp light = lamp::off;
  static constexpr auto json = json::fields("light", &room::light);
};
room darker(room now) { return {now.light == lamp::bright ? lamp::dim : lamp::off}; }

// Created results: one too large for the response buffer, one with no location.
web::created_with<huge> make_huge(const item& posted) {
  (void)posted;
  return web::created(too_big(), "/huge/1");
}
web::created_with<item> echo(item posted) { return web::created(posted); }

// A result of over 100 KiB of JSON: many_items items of 36 to 39 bytes each.
constexpr std::size_t many_items = 3000;
std::span<const item> many() {
  static const std::vector<item> all = [] {
    std::vector<item> v(many_items);
    for (std::size_t i = 0; i < v.size(); ++i) {
      v[i].id = static_cast<std::uint32_t>(i);
      (void)v[i].name.assign("abcdefghijklmnop");
    }
    return v;
  }();
  return all;
}

using api =
    web::routes<web::get<"/items/{id}", find>, web::get<"/items", list>, web::post<"/items", add>,
                web::put<"/items/{id}", replace>, web::post<"/orders", take_order>,
                web::get<"/huge", too_big>, web::get<"/nan", not_finite>,
                web::post<"/huge", make_huge>, web::post<"/echo", echo>, web::get<"/many", many>,
                web::post<"/darker", darker>>;

struct answer {
  std::uint16_t status = 0;
  std::string body;
  std::string content_type;
  std::string location;
  int location_fields = 0; // Location fields the handler added, empty ones included
  std::string accept_encoding;
};

// A request with a body, sent straight to the router as the server would call it.
struct fixture {
  static constexpr std::uint32_t buffer_size = 2048;
  // The arenas' memory: every allocation a block of its own, so fail_at = k fails the k-th.
  using arenas_t = vtr::alloc::testing::test_memory;

  fixture()
      : memory(vtr::buffer_pool::memory_required(buffer_size, 2)), pool(memory, buffer_size, 2),
        source(std::make_unique<arenas_t>()), app(db) {}

  answer send(std::string_view method, std::string_view target, std::string_view body = {},
              std::optional<std::string_view> type = "application/json",
              std::optional<vtr::http::field> extra = std::nullopt) {
    std::vector<vtr::http::field> f;
    if (type.has_value())
      f.push_back({"Content-Type", *type});
    if (extra.has_value())
      f.push_back(*extra);
    vtr::http::request_head head{};
    head.method = method;
    head.target = target;
    head.host = "example.com";
    head.fields = f.data();
    head.field_count = static_cast<std::uint32_t>(f.size());
    // The body in an exact-size heap copy, so ASan sees a read past it.
    const std::unique_ptr<std::byte[]> copy(new std::byte[body.empty() ? 1 : body.size()]);
    for (std::size_t i = 0; i < body.size(); ++i)
      copy[i] = static_cast<std::byte>(body[i]);
    vtr::alloc::arena arena(*source);
    const vtr::http::request rq(head, std::span<const std::byte>(copy.get(), body.size()), nullptr,
                                arena);
    vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
    answer a;
    {
      // With `more`, the body goes on past the response buffer, as a server's does.
      vtr::http::response rs(out, more, more != nullptr ? &source->memory() : nullptr);
      app(rq, rs);
      a.status = rs.status;
      a.content_type = std::string(rs.content_type);
      const auto bytes = out.bytes();
      a.body.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      using part = vtr::http::response_more::part;
      for (vtr::lease piece = rs.more().take(part::body); !piece.empty();
           piece = rs.more().take(part::body))
        a.body.append(reinterpret_cast<const char*>(piece.bytes().data()), piece.size());
      for (const vtr::http::field& x : rs.added())
        if (x.name == "Location") {
          a.location = std::string(x.value);
          ++a.location_fields;
        } else if (x.name == "Accept-Encoding") {
          a.accept_encoding = std::string(x.value);
        }
      used = arena.used();
    }
    return a;
  }

  std::vector<std::byte> memory;
  vtr::buffer_pool pool;
  std::unique_ptr<arenas_t> source;
  store db;
  web::router<api, store> app;
  std::size_t used = 0;             // bytes the last request left in its arena
  vtr::buffer_pool* more = nullptr; // the response's further buffers; none: refused past one
};

constexpr std::string_view problem_type = "application/problem+json";

} // namespace

TEST_CASE("web json: a described result is 200 application/json") {
  fixture f;
  const answer a = f.send("GET", "/items/0", {}, std::nullopt);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.content_type, "application/json");
  CHECK_EQ(a.body, R"({"id":0,"name":"boot"})");
  CHECK_EQ(f.send("GET", "/items/1", {}, std::nullopt).status, 404);
}

TEST_CASE("web json: a span of described types is a JSON array") {
  fixture f;
  const answer a = f.send("GET", "/items", {}, std::nullopt);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.content_type, "application/json");
  CHECK_EQ(a.body, R"([{"id":0,"name":"boot"}])");
}

TEST_CASE("web json: a posted body is read, answered 201 with Location, and kept") {
  fixture f;
  const answer a = f.send("POST", "/items", R"({"name":"serve","extra":[1,2]})");
  CHECK_EQ(a.status, 201);
  CHECK_EQ(a.content_type, "application/json");
  CHECK_EQ(a.body, R"({"id":1,"name":"serve"})");
  CHECK_EQ(a.location, "/items/new");
  CHECK_EQ(f.send("GET", "/items/1", {}, std::nullopt).body, R"({"id":1,"name":"serve"})");
  CHECK_EQ(f.app.stats().bad_request, 0u);
}

TEST_CASE("web json: a body by const reference on PUT, beside a capture") {
  fixture f;
  const answer a = f.send("PUT", "/items/0", "{\"name\":\"\x5cu0062oot2\",\"id\":9}");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, R"({"id":0,"name":"boot2"})");
}

TEST_CASE("web json: escapes and surrogate pairs decode into the arena") {
  fixture f;
  const answer a = f.send("POST", "/orders",
                          "{\"count\":2,\"note\":\"a\x5cud83d\x5cude00\x5cn\",\"lines\":[{\"name\":"
                          "\"x\"},{\"name\":\"y\"}]}");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, "two");
  CHECK_EQ(f.db.last_note.view(), "a\xf0\x9f\x98\x80\n"sv);
  CHECK(f.used > 0);
}

TEST_CASE("web json: a body that is not JSON's media type is 415") {
  fixture f;
  CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})", std::nullopt).status, 415);
  CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})", "text/plain").status, 415);
  CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})", "application/jsonx").status, 415);
  CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})", "+json").status, 415);
  CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})", "application/json; charset=latin1").status,
           415);
  CHECK_EQ(f.app.stats().unsupported_media, 5u);
  CHECK_EQ(f.db.count, 1u);
}

TEST_CASE("web json: JSON media types with a utf-8 charset or none are read") {
  const std::string_view types[] = {"Application/JSON", "application/json; charset=UTF-8",
                                    "application/json;charset=\"utf-8\"",
                                    "application/vnd.api+json", "application/json; q=1"};
  for (const std::string_view type : types) {
    fixture f;
    CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})", type).status, 201);
  }
}

TEST_CASE("web json: a bad body is 400, a problem naming the first bad member") {
  fixture f;
  const answer a = f.send("POST", "/orders", R"({"count":1,"note":"n","lines":[{"name":7}]})");
  CHECK_EQ(a.status, 400);
  CHECK_EQ(a.content_type, problem_type);
  CHECK_EQ(a.body, R"({"title":"Bad Request","status":400,"detail":"value of the wrong type",)"
                   R"("pointer":"/lines/0/name"})");
  CHECK_EQ(f.app.stats().bad_request, 1u);
  CHECK_EQ(f.used, 0u); // the arena rewound, the pointer's copy included
}

TEST_CASE("web json: each kind of bad body names its member") {
  struct bad {
    std::string_view body, detail, pointer;
  };
  const bad cases[] = {
      {R"({"note":"n","lines":[]})", "required member missing", "/count"},
      {R"({"count":1,"note":"n","lines":[],"other":1})", "unknown member", "/other"},
      {R"({"count":256,"note":"n","lines":[]})", "number out of range", "/count"},
      {R"({"count":1.5,"note":"n","lines":[]})", "number is not an integer", "/count"},
      {R"({"count":1,"note":"n","lines":[{"name":"a"},{"name":"b"},{"name":"c"}]})",
       "array or string too long", "/lines/2"},
      {R"({"count":1,"count":2})", "member named twice", "/count"},
      {R"({"count":1,"note":null,"lines":[]})", "value of the wrong type", "/note"},
      {R"({"count":1,)", "unexpected end of text", ""},
      {R"({"count":1)", "unexpected end of text", ""}, // the object's, not "/count"
      {"{\"count\":1,\"note\":\"\xff\"}", "invalid UTF-8", "/note"},
      {"", "unexpected end of text", ""},
  };
  for (const bad& c : cases) {
    fixture f;
    const answer a = f.send("POST", "/orders", c.body);
    CHECK_EQ(a.status, 400);
    CHECK_EQ(a.content_type, problem_type);
    CHECK_EQ(a.body, R"({"title":"Bad Request","status":400,"detail":")" + std::string(c.detail) +
                         R"(","pointer":")" + std::string(c.pointer) + R"("})");
  }
}

TEST_CASE("web json: a text that is none of an enumeration's names is told which there are") {
  fixture f;
  const answer good = f.send("POST", "/darker", R"({"light":"bright"})");
  CHECK_EQ(good.status, 200);
  CHECK_EQ(good.body, R"({"light":"dim"})");
  const answer a = f.send("POST", "/darker", R"({"light":"blue"})");
  CHECK_EQ(a.status, 400);
  CHECK_EQ(a.content_type, problem_type);
  CHECK_EQ(a.body, R"({"title":"Bad Request","status":400,"detail":"none of the names",)"
                   R"("pointer":"/light","names":"off, dim, bright"})");
  // Another refusal of the same type has no names to tell.
  CHECK_EQ(f.send("POST", "/darker", R"({"light":1})").body,
           R"({"title":"Bad Request","status":400,"detail":"value of the wrong type",)"
           R"("pointer":"/light"})");
}

TEST_CASE("web json: decoded strings past the arena are 413, the arena rewound") {
  fixture f;
  f.source->fail_at = 1; // the first allocation, the escaped note's
  const answer a = f.send("POST", "/orders", "{\"count\":1,\"note\":\"\x5cn\",\"lines\":[]}");
  CHECK_EQ(a.status, 413);
  CHECK_EQ(a.body, "Content Too Large\n");
  CHECK_EQ(f.used, 0u);
  CHECK(f.db.last_note.empty());
}

TEST_CASE("web json: a problem whose pointer the arena cannot hold has no pointer") {
  fixture f;
  f.source->fail_at = 1; // the pointer's
  const answer a = f.send("POST", "/orders", R"({"count":"x"})");
  CHECK_EQ(a.status, 400);
  CHECK_EQ(a.body, R"({"title":"Bad Request","status":400,"detail":"value of the wrong type"})");
}

TEST_CASE("web json: a full store answers 507") {
  fixture f;
  CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})").status, 201);
  const answer a = f.send("POST", "/items", R"({"name":"b"})");
  CHECK_EQ(a.status, 507);
  CHECK_EQ(a.body, "Server Error\n"); // the router's phrase for a 5xx it has no name for
}

TEST_CASE("web json: a 100 KiB result goes on past the response buffer, whole") {
  fixture f;
  vtr::paged_buffer_pool<> more(fixture::buffer_size);
  f.more = &more;
  const answer a = f.send("GET", "/many", {}, std::nullopt);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.content_type, "application/json");
  CHECK(a.body.size() > 100u * 1024);
  std::string expected = "[";
  for (std::size_t i = 0; i < many_items; ++i)
    expected +=
        (i ? ",{\"id\":" : "{\"id\":") + std::to_string(i) + ",\"name\":\"abcdefghijklmnop\"}";
  expected += "]";
  CHECK(a.body == expected);
  CHECK_EQ(more.stats().live_bytes, 0u); // the pieces went back as they were read
}

TEST_CASE("web json: a 100 KiB result with no further buffer left is 500 with no body") {
  fixture f;
  vtr::fixed_buffer_pool<fixture::buffer_size, 2> more;
  f.more = &more; // two buffers past the response's: not enough
  const answer a = f.send("GET", "/many", {}, std::nullopt);
  CHECK_EQ(a.status, 500);
  CHECK_EQ(a.body, "");
  CHECK_EQ(more.stats().live_bytes, 0u);
}

TEST_CASE("web json: a result larger than the response buffer, with none past it, is 500") {
  fixture f;
  const answer a = f.send("GET", "/huge", {}, std::nullopt);
  CHECK_EQ(a.status, 500);
  CHECK_EQ(a.body, "");
}

TEST_CASE("web json: a created result larger than the response buffer, with none past it, "
          "is 500, not 201") {
  fixture f;
  const answer a = f.send("POST", "/huge", R"({"name":"a"})");
  CHECK_EQ(a.status, 500);
  CHECK_EQ(a.body, "");
  CHECK_EQ(a.location_fields, 0);
}

TEST_CASE("web json: web::created without a location sends no Location field") {
  fixture f;
  const answer a = f.send("POST", "/echo", R"({"name":"a"})");
  CHECK_EQ(a.status, 201);
  CHECK_EQ(a.body, R"({"name":"a"})");
  CHECK_EQ(a.location_fields, 0);
}

TEST_CASE("web json: a non-finite double in a result is 500 with no body") {
  fixture f;
  const answer a = f.send("GET", "/nan", {}, std::nullopt);
  CHECK_EQ(a.status, 500);
  CHECK_EQ(a.body, "");
}

TEST_CASE("web json: the media type check reads type, subtype and charset") {
  using web::json_detail::is_json_media_type;
  CHECK(is_json_media_type("application/json"));
  CHECK(is_json_media_type(" application/json "));
  CHECK(is_json_media_type("application/problem+JSON"));
  CHECK(is_json_media_type("application/json; charset=utf-8; x=y"));
  CHECK(!is_json_media_type(""));
  CHECK(!is_json_media_type("json"));
  CHECK(!is_json_media_type("/json"));
  CHECK(!is_json_media_type("/a+json"));
  CHECK(!is_json_media_type("application/json; charset=utf-16"));
  CHECK(!is_json_media_type("text/json"));
  CHECK(!is_json_media_type("application/+json"));
  CHECK(is_json_media_type("application/json; charset")); // a bare parameter is skipped
}

TEST_CASE("web json: a quoted parameter value is not split at its semicolon") {
  using web::json_detail::is_json_media_type;
  CHECK(is_json_media_type("application/json; foo=\"x;charset=latin1\""));
  CHECK(is_json_media_type("application/json; foo=\"a\x5c\";charset=latin1\"; charset=utf-8"));
  CHECK(!is_json_media_type("application/json; foo=\"x;y\"; charset=latin1"));
  CHECK(is_json_media_type("application/json; charset=\"utf\x5c-8\""));
  CHECK(!is_json_media_type("application/json; charset=\"utf-8x\""));
  CHECK(!is_json_media_type("application/json; charset=\"utf-\""));
  CHECK(!is_json_media_type("application/json; charset=\"utf-8\x5c\""));
}

TEST_CASE("web json: a body with a content coding is not read as JSON") {
  fixture f;
  const answer a = f.send("POST", "/items", R"({"name":"a"})", "application/json",
                          vtr::http::field{"Content-Encoding", "gzip"});
  CHECK_EQ(a.status, 415);
  CHECK_EQ(a.body, "Unsupported Media Type\n");
  CHECK_EQ(a.accept_encoding, "identity");
  CHECK_EQ(f.app.stats().unsupported_media, 1u);
  CHECK_EQ(f.db.count, 1u);
  CHECK_EQ(f.send("POST", "/items", R"({"name":"a"})", "application/json",
                  vtr::http::field{"content-encoding", " identity , gzip"})
               .status,
           415);
  // identity, or no coding at all, is the body as sent.
  for (const std::string_view none : {"Identity, ,"sv, ""sv}) {
    fixture g;
    CHECK_EQ(g.send("POST", "/items", R"({"name":"a"})", "application/json",
                    vtr::http::field{"Content-Encoding", none})
                 .status,
             201);
  }
}

TEST_CASE("web json: every Content-Encoding field is read for a coding") {
  using web::json_detail::has_content_coding;
  const vtr::http::field plain[] = {{"Content-Type", "application/json"},
                                    {"Content-Encoding", "identity"}};
  const vtr::http::field second[] = {
      {"Content-Encoding", "identity"}, {"Accept", "*/*"}, {"CONTENT-ENCODING", "br"}};
  const vtr::http::field other[] = {{"Content-Encodings", "gzip"}, {"Transfer-Encoding", "gzip"}};
  CHECK(!has_content_coding({}));
  CHECK(!has_content_coding(plain));
  CHECK(has_content_coding(second));
  CHECK(!has_content_coding(other));
}

TEST_CASE("web json: a problem larger than the response buffer is a plain 400") {
  fixture f;
  // An unknown member whose pointer escapes each '~' to "~0": its problem body is over the
  // response buffer, its pointer within the arena.
  const answer a = f.send("POST", "/orders", "{\"" + std::string(1000, '~') + "\":1}");
  CHECK_EQ(a.status, 400);
  CHECK_EQ(a.body, "Bad Request\n");
  CHECK(a.content_type != problem_type);
}
