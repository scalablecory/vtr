// Filters (filters.hpp) at the router: which requests they run for, what comes after one that
// passes and after one that refuses, whose memory lives how long, and that what they pass
// reaches the handler. The server is a test coroutine that awaits the router's answer; a
// filter that waits does so on a gate that the test opens. The tables that must not compile
// are in web_refused.cpp and web_filter_refused.cpp.
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

#include "text_body.hpp"

namespace web = vtr::web;
namespace http = vtr::http;

namespace {

struct gate {
  std::coroutine_handle<> waiting;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiting = h; }
  void await_resume() const noexcept {}
  void open() { std::exchange(waiting, {}).resume(); }
};

// What ran, a word for each: the order is what most cases are about.
struct shop {
  std::string log;
  gate wait;
  int alive = 0; // passed values that exist
  web::cause seen{};
};

struct customer {
  std::uint32_t id = 0;
  std::string_view name; // of the request's own bytes
};
using asked = web::result<customer, web::unauthorized_t<"Bearer">, web::unavailable_t>;

asked who_asks(shop& s, const web::field<"authorization">& given) {
  s.log += "who ";
  if (given.value == "Bearer slow")
    return web::unavailable(3);
  if (!given.present || !given.value.starts_with("Bearer "))
    return web::unauthorized<"Bearer">();
  return customer{7, given.value.substr(7)};
}
web::handler_task<asked> who_asks_later(shop& s, web::field<"authorization"> given,
                                        web::arena& arena) {
  (void)arena;
  s.log += "asks ";
  co_await s.wait;
  s.log += "answered ";
  if (given.value == "Bearer broken")
    throw std::runtime_error("the table is gone");
  if (!given.present)
    co_return web::unauthorized<"Bearer">();
  co_return customer{8, given.value.substr(7)};
}

std::string_view hello(shop& s, const customer& c) {
  s.log += "hello " + std::to_string(c.id) + ' ' + std::string(c.name);
  return "hello\n";
}
std::string_view anybody(shop& s) {
  s.log += "anybody";
  return "anybody\n";
}
std::string_view needs_page(shop& s, web::required_query<"page", std::uint32_t> page,
                            const customer& c) {
  s.log += "page " + std::to_string(page.value) + " of " + std::to_string(c.id);
  return "page\n";
}
std::string_view keep(shop& s, const customer& c, web_testing::text_body text) {
  s.log += std::to_string(c.id) + " keeps " + std::string(text.text);
  return "kept\n";
}
std::string_view keep_for_nobody(shop& s, web_testing::text_body text) {
  s.log += "keeps " + std::string(text.text);
  return "kept\n";
}
web::handler_task<std::string_view> later(shop& s, const customer& c, web::arena& arena) {
  (void)arena;
  s.log += "later ";
  co_await s.wait;
  s.log += std::string(c.name);
  co_return "later\n";
}

struct plain_api
    : web::routes<
          web::get<"/open", anybody>, web::post<"/open", keep_for_nobody>,
          web::group<"/me", web::filter<who_asks>, web::get<"", hello>, web::get<"/any", anybody>,
                     web::get<"/pages", needs_page>, web::get<"/later", later>,
                     web::post<"/notes", keep>, web::post<"/short", keep, web::json_limit<4>>>> {};
struct later_api : web::routes<web::group<"", web::filter<who_asks_later>, web::get<"/me", hello>,
                                          web::get<"/later", later>>> {};
// Without a body or a coroutine anywhere.
struct small_api : web::routes<web::get<"/open", anybody>,
                               web::group<"/me", web::filter<who_asks>, web::get<"", hello>>> {};

// A body in pieces, which counts how often it was read.
struct scripted_reader {
  std::vector<std::string> pieces;
  unsigned reads = 0;
  std::size_t next = 0;
  vtr::task<http::body_stream::piece> read() {
    ++reads;
    if (next == pieces.size())
      co_return std::span<const std::byte>{};
    const std::string& p = pieces[next++];
    co_return std::as_bytes(std::span(p.data(), p.size()));
  }
};

struct answer {
  std::uint16_t status = 0;
  std::string body;
  std::vector<std::pair<std::string, std::string>> fields;
  bool threw = false;
  std::string why; // what it threw says

  [[nodiscard]] std::string field(std::string_view name) const {
    std::string all;
    for (const auto& [have, value] : fields)
      if (have == name)
        all += (all.empty() ? "" : "|") + value;
    return all;
  }
};

struct peek : http::response {
  static std::span<const http::field> fields_of(const http::response& rs) { return rs.added(); }
};

// One request at a time to one router: started by ask(), over when `done`.
struct client {
  static constexpr std::uint32_t buffer_size = 2048;
  client()
      : memory(vtr::buffer_pool::memory_required(buffer_size, 1)), pool(memory, buffer_size, 1),
        source(std::make_unique<vtr::alloc::testing::test_memory>(nullptr, 4096)) {}

  template <class Router>
  answer& ask(Router& r, std::string_view method, std::string_view target,
              std::vector<http::field> with = {}, scripted_reader* body = nullptr) {
    running.reset();
    rs.reset();
    out = {}; // the pool has one buffer
    fields = std::move(with);
    head = {};
    head.method = method;
    head.target = target;
    head.host = "example.com";
    head.fields = fields.data();
    head.field_count = static_cast<std::uint32_t>(fields.size());
    if (body != nullptr) {
      head.body = http::framing::chunked;
      stream.emplace(*body);
    }
    lent = {nullptr, nullptr, 0, 0, 0, true, body != nullptr ? &*stream : nullptr};
    arena.emplace(*source);
    if (target_in_arena)
      head.target = arena->copy(target).value(); // NOLINT(value-call): a test's memory
    rq.emplace(head, std::span<const std::byte>{}, &lent, *arena);
    out = pool.try_acquire(http::response::header_room);
    rs.emplace(out);
    got = {};
    done = false;
    running.emplace(r(*rq, *rs));
    vtr::start_detached(run());
    return got;
  }
  // The connection ends while the request is under way: its frames go.
  void hang_up() { running.reset(); }

  vtr::task<void> run() {
    try {
      co_await *running;
    } catch (const std::exception& thrown) {
      got.threw = true;
      got.why = thrown.what();
    }
    got.status = rs->status;
    const auto bytes = out.bytes();
    got.body.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    for (const http::field& each : peek::fields_of(*rs))
      got.fields.emplace_back(each.name, each.value);
    done = true;
  }

  std::vector<std::byte> memory;
  vtr::buffer_pool pool;
  std::unique_ptr<vtr::alloc::testing::test_memory> source;
  std::vector<http::field> fields;
  bool target_in_arena = false; // as a server has it: the request's arena holds the head
  http::request_head head{};
  std::optional<http::body_stream> stream;
  vtr::http::detail::detach_state lent{};
  std::optional<vtr::alloc::arena> arena;
  std::optional<http::request> rq;
  vtr::lease out;
  std::optional<http::response> rs;
  std::optional<web::pulled_response> running;
  answer got;
  bool done = false;
};

const http::field ann{"Authorization", "Bearer ann"};

} // namespace

TEST_CASE("web filter: what it passes reaches the handler, and lives with the request") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/me", {{"X-Other", "1"}, ann});
  REQUIRE(c.done);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, "hello\n");
  CHECK_EQ(s.log, "who hello 7 ann");
}

TEST_CASE("web filter: its refusal is the answer, with its status, field and body") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/me");
  REQUIRE(c.done);
  CHECK_EQ(a.status, 401);
  CHECK_EQ(a.body, "Unauthorized\n");
  CHECK_EQ(a.field("WWW-Authenticate"), "Bearer");
  CHECK_EQ(s.log, "who ");
  c.ask(app, "GET", "/me", {{"Authorization", "Bearer slow"}});
  CHECK_EQ(a.status, 503);
  CHECK_EQ(a.field("Retry-After"), "4"); // rounded up to a power of two
}

TEST_CASE("web filter: it refuses for a handler that does not take what it passes") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/me/any");
  CHECK_EQ(a.status, 401);
  CHECK_EQ(s.log, "who ");
  s.log.clear();
  c.ask(app, "GET", "/me/any", {ann});
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "who anybody");
}

TEST_CASE("web filter: it runs before the handler's own parameters are looked at") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/me/pages?page=none");
  CHECK_EQ(a.status, 401); // a stranger does not learn what the route asks for
  c.ask(app, "GET", "/me/pages?page=none", {ann});
  CHECK_EQ(a.status, 400);
  s.log.clear();
  c.ask(app, "GET", "/me/pages?page=3", {ann});
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "who page 3 of 7");
}

TEST_CASE("web filter: no byte of the body is read for a request that it refuses") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  scripted_reader stranger{.pieces = {"let me ", "in"}};
  const answer& a = c.ask(app, "POST", "/me/notes", {}, &stranger);
  REQUIRE(c.done);
  CHECK_EQ(a.status, 401);
  CHECK_EQ(stranger.reads, 0u);
  s.log.clear();
  scripted_reader known{.pieces = {"a bil", "l"}};
  c.ask(app, "POST", "/me/notes", {ann}, &known);
  REQUIRE(c.done);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(known.reads, 3u);
  CHECK_EQ(s.log, "who 7 keeps a bill");
}

TEST_CASE("web filter: a route's body limit holds behind it") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  scripted_reader fits{.pieces = {"four"}};
  const answer& a = c.ask(app, "POST", "/me/short", {ann}, &fits);
  CHECK_EQ(a.status, 200);
  scripted_reader more{.pieces = {"four", "5"}};
  c.ask(app, "POST", "/me/short", {ann}, &more);
  CHECK_EQ(a.status, 413);
  scripted_reader strange{.pieces = {"four", "5"}};
  c.ask(app, "POST", "/me/short", {}, &strange);
  CHECK_EQ(a.status, 401);
}

TEST_CASE("web filter: routes outside its group, and requests without a route, do not run it") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/open");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "anybody");
  s.log.clear();
  scripted_reader note{.pieces = {"a no", "te"}};
  c.ask(app, "POST", "/open", {}, &note);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "keeps a note");
  s.log.clear();
  c.ask(app, "GET", "/me/none");
  CHECK_EQ(a.status, 404);
  c.ask(app, "PUT", "/me");
  CHECK_EQ(a.status, 405);
  CHECK_EQ(a.field("Allow"), "GET, HEAD");
  CHECK_EQ(s.log, "");
  c.ask(app, "HEAD", "/me");
  CHECK_EQ(a.status, 401); // a HEAD is its GET's
}

TEST_CASE("web filter: a table without a body or a coroutine has them too") {
  shop s;
  web::router<small_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/me", {ann});
  CHECK_EQ(a.status, 200);
  c.ask(app, "GET", "/me");
  CHECK_EQ(a.status, 401);
  c.ask(app, "GET", "/open");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "who hello 7 annwho anybody");
}

namespace {
template <class List, class Head>
struct listed;
template <class... Heads, class Head>
struct listed<http::head_list<Heads...>, Head>
    : std::bool_constant<(std::same_as<Heads, Head> || ...)> {};
} // namespace

TEST_CASE("web filter: the head of a filter's refusal is prepared, as a handler's is") {
  using heads = web::router<small_api, shop>::prepared_heads;
  CHECK((listed<heads, web::detail::text_head<401>>::value));
  CHECK((listed<heads, web::detail::text_head<503>>::value));
  CHECK((!listed<heads, web::detail::text_head<403>>::value));
}

TEST_CASE("web filter: a credential sent twice is 400, and nobody chooses between them") {
  shop s;
  web::router<plain_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/me", {ann, {"authorization", "Bearer eve"}});
  CHECK_EQ(a.status, 400);
  CHECK_EQ(s.log, "");
}

TEST_CASE("web filter: one that waits passes on what it finds, to a handler that waits too") {
  shop s;
  web::router<later_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/later", {ann});
  CHECK(!c.done);
  CHECK_EQ(s.log, "asks ");
  s.wait.open();
  CHECK(!c.done);
  CHECK_EQ(s.log, "asks answered later ");
  s.wait.open();
  REQUIRE(c.done);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, "later\n");
  CHECK_EQ(s.log, "asks answered later ann");
  c.ask(app, "GET", "/me");
  s.wait.open();
  REQUIRE(c.done);
  CHECK_EQ(a.status, 401);
}

TEST_CASE("web filter: what one that waits throws is the request's failure, its route named") {
  shop s;
  web::router<later_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/me", {{"Authorization", "Bearer broken"}});
  const std::coroutine_handle<> first = std::exchange(s.wait.waiting, {});
  client other; // meanwhile another route's request waits in the filter
  other.ask(app, "GET", "/later", {{"Authorization", "Bearer cat"}});
  first.resume();
  REQUIRE(c.done);
  CHECK(a.threw);
  CHECK_EQ(s.log, "asks asks answered ");
  app.on_failure(c.head, nullptr);
  CHECK_EQ(app.last_failure().path, "/me");
  other.hang_up();
}

// --- several filters --------------------------------------------------------------------------

namespace {

// A value that counts itself, and says when it goes.
template <char Name>
struct counted {
  shop* of = nullptr;
  counted() noexcept = default;
  explicit counted(shop& s) noexcept : of(&s) { ++s.alive; }
  counted(counted&& other) noexcept : of(std::exchange(other.of, nullptr)) {}
  counted& operator=(counted&& other) noexcept {
    std::swap(of, other.of);
    return *this;
  }
  ~counted() {
    if (of == nullptr)
      return;
    --of->alive;
    of->log += '~';
    of->log += Name;
  }
};
using first_value = counted<'a'>;
using second_value = counted<'b'>;

web::result<first_value, web::forbidden_t> outer(shop& s, std::uint32_t id) {
  s.log += "outer " + std::to_string(id) + ' ';
  return first_value(s);
}
web::result<second_value, web::forbidden_t> inner(shop& s, const first_value& a, std::uint32_t id,
                                                  std::uint32_t lamp,
                                                  const web::query<"no", bool>& no) {
  s.log += "inner " + std::to_string(id) + ' ' + std::to_string(lamp) + ' ';
  if (no.value || a.of != &s)
    return web::forbidden();
  return second_value(s);
}
std::string_view both(shop& s, const first_value& a, const second_value& b, std::uint32_t id,
                      std::uint32_t lamp, std::string_view part) {
  s.log += std::to_string(s.alive) + " alive " + std::to_string(id) + std::to_string(lamp) +
           std::string(part);
  return a.of == &s && b.of == &s ? "both\n" : "torn\n";
}
std::string_view only_outer(shop& s, const first_value&, std::uint32_t) {
  s.log += "handler ";
  return "outer\n";
}

struct nested_api
    : web::routes<
          web::group<"/shops/{shop}", web::filter<outer>, web::get<"", only_outer>,
                     web::group<"/lamps/{lamp}", web::filter<inner>, web::get<"/{part}", both>>>> {
};

} // namespace

TEST_CASE("web filter: an outer group's runs first, and an inner one binds what it passed") {
  shop s;
  web::router<nested_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/shops/4/lamps/5/base");
  REQUIRE(c.done);
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, "both\n");
  // Each is there until the response is written; the last one, which may refer to the first,
  // goes before it.
  CHECK_EQ(s.log, "outer 4 inner 4 5 2 alive 45base~b~a");
  CHECK_EQ(s.alive, 0);
}

TEST_CASE("web filter: after an inner one's refusal the outer one's value goes") {
  shop s;
  web::router<nested_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/shops/4/lamps/5/base?no=true");
  CHECK_EQ(a.status, 403);
  CHECK_EQ(a.body, "Forbidden\n");
  CHECK_EQ(s.log, "outer 4 inner 4 5 ~a");
  s.log.clear();
  c.ask(app, "GET", "/shops/4");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "outer 4 handler ~a");
}

namespace {

// Three filters, of which the one that the query names refuses, each in words of its own.
template <int K>
struct step_value {
  int step = K;
};
template <int K>
web::result<step_value<K>, web::unauthorized_t<"Bearer">, web::forbidden_t, web::conflict_t>
step(shop& s, const web::query<"stop", int>& stop) {
  s.log += std::to_string(K);
  if (stop.value == K) {
    if constexpr (K == 1)
      return web::unauthorized<"Bearer">();
    else if constexpr (K == 2)
      return web::forbidden();
    else
      return web::conflict();
  }
  return step_value<K>{};
}
std::string_view after_three(shop& s, const step_value<1>& a, const step_value<2>& b,
                             const step_value<3>& c) {
  s.log += "secret" + std::to_string(a.step + b.step + c.step);
  return "secret\n";
}
struct three_api
    : web::routes<web::group<"", web::filter<step<1>>, web::filter<step<2>>,
                             web::group<"", web::filter<step<3>>, web::get<"/", after_three>>>> {};

} // namespace

TEST_CASE("web filter: whichever of three refuses, nothing after it runs or answers") {
  shop s;
  web::router<three_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/");
  CHECK_EQ(a.body, "secret\n");
  CHECK_EQ(s.log, "123secret6");
  struct {
    std::string_view target, log, body;
    std::uint16_t status;
  } const refusals[] = {{"/?stop=1", "1", "Unauthorized\n", 401},
                        {"/?stop=2", "12", "Forbidden\n", 403},
                        {"/?stop=3", "123", "Conflict\n", 409}};
  for (const auto& r : refusals) {
    s.log.clear();
    c.ask(app, "GET", r.target);
    CHECK_EQ(a.status, r.status);
    CHECK_EQ(a.body, r.body);
    CHECK_EQ(s.log, r.log);
  }
}

namespace {

// A filter that hands on what another server said, whose status is 0 after a failed call.
web::result<customer> forwards(shop& s) {
  s.log += "asks ";
  return web::status{0};
}
web::handler_task<web::result<customer>> forwards_later(shop& s, web::arena& arena) {
  (void)arena;
  s.log += "asks ";
  co_return web::status{0};
}
struct forward_api
    : web::routes<web::group<"/now", web::filter<forwards>, web::get<"", hello>>,
                  web::group<"/later", web::filter<forwards_later>, web::get<"", hello>>> {};

} // namespace

TEST_CASE("web filter: a status of 0 is nobody's: 500, and the handler does not run") {
  shop s;
  web::router<forward_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/now");
  CHECK_EQ(a.status, 500);
  c.ask(app, "GET", "/later");
  CHECK_EQ(a.status, 500);
  CHECK_EQ(s.log, "asks asks ");
}

namespace {

// Takes memory, gives all of it back and writes over what it can get then.
template <class T, T Value>
web::result<T, web::forbidden_t> wipes(web::arena& arena) {
  for (int round = 0; round < 2; ++round) {
    for (const std::size_t bytes : {900, 3000}) {
      void* const at = arena.allocate(bytes, 1);
      if (at == nullptr)
        return web::forbidden();
      std::memset(at, 'x', bytes);
    }
    arena.release();
  }
  return Value;
}
struct mark_a {
  int is = 0;
};
struct mark_b {
  int is = 0;
};
struct in_arena {
  std::string_view text;
};
web::result<in_arena, web::forbidden_t> writes(web::arena& arena) {
  const auto text = arena.copy("written by the second filter");
  if (!text)
    return web::forbidden();
  return in_arena{*text};
}
std::string_view reads_back(shop& s, const in_arena& found, const mark_a& a, const mark_b& b) {
  s.log += std::string(found.text) + ' ' + std::to_string(a.is + b.is);
  return "ok\n";
}
struct wiping_api
    : web::routes<web::group<"", web::filter<wipes<mark_a, mark_a{3}>>, web::filter<writes>,
                             web::filter<wipes<mark_b, mark_b{4}>>, web::get<"/", reads_back>>> {};

} // namespace

TEST_CASE("web filter: one that gives its arena back takes nobody else's memory with it") {
  shop s;
  web::router<wiping_api, shop> app(s);
  client c;
  c.target_in_arena = true;
  const answer& a = c.ask(app, "GET", "/");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "written by the second filter 7");
  CHECK_EQ(c.head.target, "/");
}

namespace {

// Text in the filter's arena, which the value reads once more when it goes.
struct note {
  shop* of = nullptr;
  std::string_view text;
  note() noexcept = default;
  note(shop& s, std::string_view t) noexcept : of(&s), text(t) {}
  note(note&& other) noexcept : of(std::exchange(other.of, nullptr)), text(other.text) {}
  note& operator=(note&& other) noexcept {
    std::swap(of, other.of);
    std::swap(text, other.text);
    return *this;
  }
  ~note() {
    if (of != nullptr)
      of->log += "~" + std::string(text);
  }
};
web::result<note, web::forbidden_t> notes(shop& s, const web::query<"before", std::uint32_t>& taken,
                                          web::arena& arena) {
  if (arena.allocate(taken.value, 1) == nullptr)
    return web::forbidden();
  const auto text = arena.copy("a note");
  if (!text)
    return web::forbidden();
  return note(s, *text);
}
// Handlers that take the request's memory and give it back before they are done.
void drop(const http::request& rq) {
  vtr::alloc::arena mine(*rq.arena().memory());
  rq.take_arena(mine);
}
std::string_view drops(shop& s, const note& n, const http::request& rq) {
  drop(rq);
  s.log += std::string(n.text);
  return "ok\n";
}
web::handler_task<std::string_view> drops_later(shop& s, const note& n, const http::request& rq) {
  drop(rq);
  s.log += std::string(n.text) + ' ';
  co_await s.wait;
  s.log += std::string(n.text);
  co_return "ok\n";
}
struct dropping_api : web::routes<web::group<"", web::filter<notes>, web::get<"/now", drops>,
                                             web::get<"/later", drops_later>>> {};

} // namespace

TEST_CASE("web filter: what it passed outlives the request's memory, which a handler may drop") {
  // The note lies in the arena's first bytes, or in a page that it took.
  for (const std::string_view before : {"?before=8", "?before=2000"}) {
    shop s;
    web::router<dropping_api, shop> app(s);
    client c;
    c.target_in_arena = true;
    const answer& a = c.ask(app, "GET", "/now" + std::string(before));
    CHECK_EQ(a.status, 200);
    CHECK_EQ(s.log, "a note~a note");
    s.log.clear();
    c.ask(app, "GET", "/later" + std::string(before));
    CHECK(!c.done);
    s.wait.open();
    REQUIRE(c.done);
    CHECK_EQ(a.body, "ok\n");
    CHECK_EQ(s.log, "a note a note~a note");
  }
}

namespace {

// A filter that hands on the status with which another server answered it.
struct other_server {
  std::uint16_t says = 0;
};
web::result<customer> relays(other_server& other) { return web::status{other.says}; }
web::handler_task<web::result<customer>> relays_later(shop& s, other_server& other,
                                                      web::arena& arena) {
  (void)arena;
  co_await s.wait;
  co_return web::status{other.says};
}
struct relay_api
    : web::routes<web::get<"/open", anybody>,
                  web::group<"/now", web::filter<relays>, web::get<"", hello>>,
                  web::group<"/later", web::filter<relays_later>, web::get<"", hello>>> {};

} // namespace

TEST_CASE("web filter: a status that refuses nobody is a failure, which names the filter") {
  shop here;
  other_server other;
  web::router<relay_api, shop, other_server> app(here, other);
  client c;
  client meanwhile; // whose request has another route
  const answer& a = c.got;
  const auto ask = [&](std::string_view path, int code) {
    other.says = static_cast<std::uint16_t>(code);
    meanwhile.ask(app, "GET", "/open");
    c.ask(app, "GET", path);
    if (!c.done) {
      meanwhile.ask(app, "GET", "/open");
      here.wait.open();
    }
    here.log = here.log.substr(here.log.rfind("anybody") + 7);
    return c.done;
  };
  for (const std::string_view path : {"/now", "/later"}) {
    const std::string name = path == "/now" ? "relays" : "relays_later";
    for (const int code : {1, 100, 200, 201, 204, 302, 304, 399, 600, 65535}) {
      REQUIRE(ask(path, code));
      CHECK(a.threw); // which a server answers with 500
      CHECK(a.why.ends_with(name));
      CHECK_EQ(here.log, "");
      app.on_failure(c.head, nullptr);
      CHECK_EQ(app.last_failure().path, path);
    }
    for (const int code : {400, 403, 599}) {
      REQUIRE(ask(path, code));
      CHECK(!a.threw);
      CHECK_EQ(a.status, code);
      CHECK_EQ(here.log, "");
    }
  }
}

namespace {

struct account {
  int balance = 5;
  [[nodiscard]] std::string_view show() const { return balance == 5 ? "five\n" : "changed\n"; }
};
web::result<account, web::forbidden_t> whose_account() { return account{}; }
web::result<step_value<1>, web::forbidden_t> spends(account mine) {
  mine.balance = 0;
  return step_value<1>{mine.balance};
}
std::string_view spends_too(account mine) { return mine.balance-- == 5 ? "copy\n" : "changed\n"; }
struct account_api
    : web::routes<web::group<"", web::filter<whose_account>, web::filter<spends>,
                             web::get<"/", &account::show>, web::get<"/mine", spends_too>>> {};

} // namespace

TEST_CASE("web filter: a copy of what it passed is the function's own") {
  web::router<account_api> app;
  client c;
  const answer& a = c.ask(app, "GET", "/");
  CHECK_EQ(a.body, "five\n");
  c.ask(app, "GET", "/mine");
  CHECK_EQ(a.body, "copy\n");
}

namespace {

web::handler_task<web::result<second_value, web::forbidden_t>> waits(shop& s, const first_value& a,
                                                                     web::arena& arena) {
  (void)arena;
  const second_value local(s);
  co_await s.wait;
  co_return a.of == &s ? web::result<second_value, web::forbidden_t>(second_value(s))
                       : web::forbidden();
}
web::result<first_value, web::forbidden_t> at_once(shop& s) { return first_value(s); }
web::handler_task<void> waits_too(shop& s, const second_value& b, web::arena& arena) {
  (void)arena;
  co_await s.wait;
  s.log += b.of == &s ? "whole " : "torn ";
}
struct waiting_api
    : web::routes<
          web::group<"", web::filter<at_once>, web::filter<waits>, web::get<"/", waits_too>>> {};

} // namespace

TEST_CASE("web filter: a connection that ends while a filter or the handler waits leaves nothing") {
  for (int opened = 0; opened < 3; ++opened) {
    shop s;
    web::router<waiting_api, shop> app(s);
    client c;
    c.ask(app, "GET", "/");
    for (int i = 0; i < opened; ++i)
      s.wait.open();
    CHECK_EQ(c.done, opened == 2);
    if (opened != 2) {
      CHECK_EQ(s.alive, 2);
      c.hang_up();
    } else {
      CHECK_EQ(s.log, "~bwhole ~b~a");
    }
    CHECK_EQ(s.alive, 0);
  }
}

namespace {

// Its frame is larger than the first bytes of a filter's arena.
web::handler_task<web::result<second_value, web::forbidden_t>> waits_large(shop& s,
                                                                           web::arena& arena) {
  (void)arena;
  char kept[3000];
  std::memset(kept, 'k', sizeof kept);
  co_await s.wait;
  s.log += std::string_view(kept, sizeof kept).find_first_not_of('k') == std::string_view::npos
               ? 'k'
               : 'x';
  co_return second_value(s);
}
std::string_view takes_second(shop& s, const second_value&) {
  s.log += " ok ";
  return "ok\n";
}
struct large_api : web::routes<web::group<"", web::filter<at_once>, web::filter<waits_large>,
                                          web::get<"/", takes_second>>> {};

} // namespace

TEST_CASE("web filter: without memory for its frame the answer is 500, and no handler runs") {
  shop s;
  web::router<large_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/");
  s.wait.open();
  CHECK_EQ(a.status, 200);
  CHECK_EQ(s.log, "k ok ~b~a");
  s.log.clear();
  c.source->none = true;
  c.ask(app, "GET", "/");
  REQUIRE(c.done);
  CHECK_EQ(a.status, 500);
  CHECK_EQ(s.log, "~a");
  CHECK_EQ(app.stats().no_room, 1u);
}

// --- what a host has to give ------------------------------------------------------------------

namespace {

struct clock_state {
  int now = 0;
};
struct seen_at {
  int when = 0;
  web::cause why{};
};
web::result<seen_at, web::forbidden_t> look(const clock_state& clock, web::cause why) {
  return seen_at{clock.now, why};
}
std::string_view tell(shop& s, const seen_at& at) {
  s.log += std::to_string(at.when) + ' ' + std::to_string(at.why.id);
  return "told\n";
}
struct cause_api : web::routes<web::group<"", web::filter<look>, web::get<"/", tell>>> {};

} // namespace

TEST_CASE("web filter: a host sees the state and the cause that a filter takes") {
  CHECK((web::binds_state<cause_api, clock_state>));
  CHECK(web::binds_cause<cause_api>);
  CHECK((!web::binds_state<small_api, clock_state>));
  CHECK(!web::binds_cause<small_api>);
  shop s;
  clock_state clock{12};
  web::cause_source source{{34}};
  web::router<cause_api, shop, clock_state, web::cause_source> app(s, clock, source);
  client c;
  c.ask(app, "GET", "/");
  CHECK_EQ(s.log, "12 34");
}

namespace {

struct opening {
  int hour = 0;
};
struct hours {
  int from = 0;
  web::result<opening, web::forbidden_t> now() const { return opening{from}; }
};
struct minutes {
  int past = 0;
};
web::result<minutes, web::forbidden_t> exactly(const clock_state& clock, opening at) {
  return minutes{at.hour * 60 + clock.now};
}
std::string_view opens(shop& s, const hours& of, opening at, const minutes& all) {
  s.log += std::to_string(of.from) + ' ' + std::to_string(at.hour) + ' ' + std::to_string(all.past);
  return "open\n";
}
struct hours_api
    : web::routes<
          web::group<"", web::filter<&hours::now>, web::filter<exactly>, web::get<"/", opens>>> {};
// Here no route takes the hours, but the filter alone.
std::string_view opens_at(shop&, opening) { return "open\n"; }
struct door_api : web::routes<web::group<"", web::filter<&hours::now>, web::get<"/", opens_at>>> {};

} // namespace

TEST_CASE("web filter: its state objects may be const, beside what other filters pass") {
  CHECK((web::binds_state<door_api, const hours>));
  CHECK((web::binds_state<hours_api, const hours>));
  CHECK((web::binds_state<cause_api, const clock_state>));
  shop s;
  const hours of{9};
  const clock_state clock{12};
  web::router<hours_api, shop, const hours, const clock_state> app(s, of, clock);
  client c;
  c.ask(app, "GET", "/");
  CHECK_EQ(s.log, "9 9 552");
}

namespace {

std::string_view lamps_text(const customer&) { return "lamps\n"; }
struct negotiated_api
    : web::routes<web::group<"", web::filter<who_asks>,
                             web::get<"/lamps", lamps_text, web::accepts<"text/plain">>>> {};

} // namespace

TEST_CASE("web filter: an answer chosen by Accept says so once, its refusal too") {
  shop s;
  web::router<negotiated_api, shop> app(s);
  client c;
  const answer& a = c.ask(app, "GET", "/lamps", {ann, {"Accept", "text/plain"}});
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.field("Vary"), "Accept");
  c.ask(app, "GET", "/lamps", {{"Accept", "text/plain"}});
  CHECK_EQ(a.status, 401);
  CHECK_EQ(a.field("Vary"), "Accept");
}

TEST_CASE("web field: a handler binds one in any letter case, and an absent one as absent") {
  struct found {
    std::string text;
  };
  struct api : web::routes<web::get<"/", [](found& f, const web::field<"x-shop">& given) {
    f.text = given.present ? "is " + std::string(given.value) : "none";
    return "ok\n";
  }>> {};
  found f;
  web::router<api, found> app(f);
  const auto ask = [&](std::initializer_list<http::field> with) {
    std::vector<http::field> fields(with);
    http::request_head head{};
    head.method = "GET";
    head.target = "/";
    head.fields = fields.data();
    head.field_count = static_cast<std::uint32_t>(fields.size());
    client c;
    vtr::alloc::arena arena(*c.source);
    const http::request rq(head, {}, nullptr, arena);
    vtr::lease out = c.pool.try_acquire(http::response::header_room);
    http::response rs(out);
    app(rq, rs);
    return rs.status;
  };
  CHECK_EQ(ask({{"X-SHOP", "one"}, {"X-Shops", "two"}}), 200);
  CHECK_EQ(f.text, "is one");
  CHECK_EQ(ask({{"x-shop", ""}}), 200);
  CHECK_EQ(f.text, "is ");
  CHECK_EQ(ask({{"y-shop", "one"}}), 200);
  CHECK_EQ(f.text, "none");
  f.text.clear();
  CHECK_EQ(ask({{"x-shop", "one"}, {"X-Shop", "one"}}), 400);
  CHECK_EQ(f.text, "");
}
