// web::serve when the machine runs out of memory at any step: the client gets a 503 or a closed
// connection at once, nothing panics, and the next request is answered. This program can refuse
// each block of the default pool in turn, and its pages come from the test, which can end them.
#include "secure_caller.hpp"

#include <new>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/allocators/testing/refusing_pages.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace lamp_house;
using refused_frames::refuse_nth;

namespace {

// More steps than any request here has.
constexpr std::size_t too_many_steps = 200;

// A client here hears nothing more for seconds while memory is short, and a connection that
// finds none for its small room then ends the program (decision 0295).
constexpr web::times never_quiet{.quiet = {}};

// How often each end was seen.
struct seen {
  int answered = 0, refused = 0, closed = 0;
  int failed = 0; // a 500: the handler's own frame, or one that it called, was refused
  int client = 0;
};

// The pool refuses its n-th block, or that and all later ones.
struct refused_block {
  std::size_t which, count;
  std::optional<refuse_nth> now{};
  bool reached = false; // the request asked for that many

  void begin() { now.emplace(which, count); }
  void end() {
    if (now)
      reached = now->refused() != 0;
    now.reset();
  }
};

// No page is left; what the pool has in its own blocks, it still has.
struct no_pages {
  static constexpr std::size_t page = 4096;
  std::vector<std::pair<void*, std::size_t>> taken{};

  void begin() {
    alloc::testing::no_more_pages = true;
    for (std::size_t size = 16 * page; size >= page; size /= 2) // each size has a list of its own
      while (void* const one = alloc::pages::allocate(size)) {
        REQUIRE(taken.size() < 100'000);
        taken.emplace_back(one, size);
      }
  }
  void end() {
    alloc::testing::no_more_pages = false;
    for (const auto& [one, size] : taken)
      alloc::pages::deallocate(one, size);
    taken.clear();
  }
};

// Asks once while memory is short, and once more when it is not. The client may get the whole
// answer, a 503, a 413 when a pulling body route's body did not fit the arena, a 500 when it
// was the handler that got no memory, or a connection that is closed before an answer. Never
// silence. `whole` is the start of the whole answer, and `then` what is asked once more.
template <class Shortage>
task<void> ask(made_up_network& net, std::string request, Shortage& shortage, seen& all,
               std::string_view whole = "HTTP/1.1 200", std::string then = get("/porch")) {
  {
    caller one(net);
    std::string got;
    bool taken = false;
    shortage.begin();
    try {
      taken = co_await one.connect();
      if (taken)
        (void)co_await one.say(std::move(request));
      if (taken)
        got = co_await one.hear(5_s);
      shortage.end();
      const std::string status = got.substr(0, 12);
      if (status == "HTTP/1.1 503" || status == "HTTP/1.1 413")
        ++all.refused;
      else if (status == "HTTP/1.1 500")
        ++all.failed;
      else if (status == whole)
        ++all.answered;
      else {
        ++all.closed;
        CHECK_EQ(status, "");
        CHECK(!taken || one.closed);
      }
    } catch (const vtr::out_of_space&) { // the client's own part
      ++all.client;
    } catch (const std::bad_alloc&) {
      ++all.client;
    }
    shortage.end();
  }
  const std::string after = co_await answer_to(net, std::move(then));
  CHECK(has(after, "\r\n\r\noff"));
}

// A request for each kind of route, and one whose body does not fit into the receive buffer.
std::vector<std::string> requests() {
  return {get("/porch"), get("/think"), get("/news"),
          "PUT /note HTTP/1.1\r\nHost: localhost\r\nContent-Length: 40000\r\n\r\n" +
              std::string(40000, 'n')};
}
std::string_view note(web::body_bytes body) { return body.size() == 40000 ? "noted" : "(cut)"; }
struct noting_api : web::routes<web::get<"/porch", porch>, web::get<"/think", think>,
                                web::events<"/news", news>, web::put<"/note", note>> {};

// A scene in which `request` is asked while memory is short.
template <class Shortage>
struct short_scene : scene {
  std::string request;
  seen* all;
  Shortage shortage;
  template <class... How>
  short_scene(std::string what, seen& where, How... how)
      : request(std::move(what)), all(&where), shortage{how...} {}
};

// The same over https. The client's own connection takes as much memory as the server's.
template <class Shortage>
task<void> ask_in_secret(short_scene<Shortage>& on) {
  (void)co_await on.sleep(1_ms);
  {
    const auto start = on.net.loop().now();
    std::string got;
    on.shortage.begin();
    try {
      secure_caller one(on.net);
      co_await one.connect();
      co_await one.say(on.request);
      got = co_await one.hear(5_s);
      CHECK(!got.empty() || one.goodbye);
    } catch (const vtr::failure&) { // the client's own part, or the server hung up
      ++on.all->closed;
    } catch (const std::bad_alloc&) {
      ++on.all->client;
    }
    on.shortage.end();
    on.all->answered += got.starts_with("HTTP/1.1 200");
    // The handler thinks for two seconds, and after an answer hear() waits for five more.
    CHECK(on.net.loop().now() - start < (got.empty() ? 3_s : 8_s));
  }
  std::string heard;
  try {
    secure_caller after(on.net);
    co_await after.connect();
    co_await after.say(get("/porch"));
    heard = co_await after.hear();
  } catch (const vtr::failure& e) {
    heard = e.what();
  }
  CHECK_EQ(heard.substr(heard.size() - 7), "\r\n\r\noff");
  on.stop();
}

void refuses_each(std::size_t count) {
  for (const std::string& request : requests()) {
    seen all;
    bool more = true;
    for (std::size_t n = 1; more; ++n) {
      REQUIRE(n < too_many_steps);
      short_scene<refused_block> at(request, all, n, count);
      play<noting_api>(
          at,
          [](short_scene<refused_block>& on) -> task<void> {
            (void)co_await on.sleep(1_ms);
            co_await ask(on.net, on.request, on.shortage, *on.all);
            on.stop();
          },
          never_quiet);
      more = at.shortage.reached;
    }
    CHECK(all.answered >= 1);
    CHECK(all.refused + all.closed >= 1);
  }
}

} // namespace

TEST_CASE("web server: a block refused at any step costs one request, and is told at once") {
  refuses_each(1);
}

TEST_CASE("web server: a pool that stays empty from any step on is told at once") {
  refuses_each(refuse_nth::every_later);
}

TEST_CASE("web server: without a page for its buffers a request is refused, and later served") {
  for (const std::string& request : requests()) {
    // Another connection stays open and keeps the buffer that the pool has.
    seen all;
    short_scene<no_pages> at(request, all);
    play<noting_api>(
        at,
        [](short_scene<no_pages>& on) -> task<void> {
          caller other(on.net);
          (void)co_await other.connect();
          (void)co_await other.say(get("/porch"));
          const std::string first = co_await other.hear();
          CHECK(has(first, "\r\n\r\noff"));
          co_await ask(on.net, on.request, on.shortage, *on.all);
          on.stop();
        },
        never_quiet);
    CHECK_EQ(all.refused + all.closed, 1);
  }
}

TEST_CASE("web server: without a page for its keys a secure connection is closed at once") {
  seen all;
  short_scene<no_pages> at(get("/porch"), all);
  play<noting_api>(at, ask_in_secret<no_pages>, kept);
  CHECK_EQ(all.answered, 0);
}

// What the server says to who has not signed in, and to who does, while memory is short.
task<void> knocks(short_scene<refused_block>& on) {
  (void)co_await on.sleep(1_ms);
  const std::string right = web::testing::detail::basic_field("k7qm-x3fd-9tzp");
  co_await ask(on.net, on.request, on.shortage, *on.all,
               on.request.starts_with("GET") ? "HTTP/1.1 403" : "HTTP/1.1 303",
               "GET /porch HTTP/1.1\r\nHost: localhost\r\nAuthorization: " + right + "\r\n\r\n");
  on.stop();
}

TEST_CASE("web server: with a password, a stranger who gets no memory is told at once too") {
  const std::string form = "password=k7qm-x3fd-9tzp";
  for (const std::string& request :
       {get("/porch"), "POST /?vtr-password-form-8d2f41c6 HTTP/1.1\r\nHost: localhost\r\n"
                       "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
                           std::to_string(form.size()) + "\r\n\r\n" + form})
    for (const std::size_t count : {std::size_t{1}, std::size_t{refuse_nth::every_later}}) {
      seen all;
      bool more = true;
      for (std::size_t n = 1; more; ++n) {
        REQUIRE(n < too_many_steps);
        short_scene<refused_block> at(request, all, n, count);
        const std::string_view file = "k7qm-x3fd-9tzp\n";
        const auto bytes = std::as_bytes(std::span(file));
        at.net.files()["house.password"].bytes.assign(bytes.begin(), bytes.end());
        play<noting_api>(at, knocks, web::password{.kept = web::kept_in("house.password")},
                         never_quiet);
        more = at.shortage.reached;
      }
      CHECK(all.answered >= 1);
      CHECK(all.closed >= 1);
      if (count == 1) { // one block of what answers a stranger, and the server's others are there
        CHECK(all.failed >= 1);
        CHECK(all.refused >= 1);
      }
    }
}

// The machine comes to its network while memory is short, for ten seconds.
task<void> gets_a_name(short_scene<refused_block>& on) {
  co_await on.sleep(1_s);
  on.shortage.begin();
  on.net.join(net::testing::made_up_link::cable);
  co_await on.sleep(10_s);
  on.shortage.end();
  const std::string page = co_await answer_to(on.net, get("/porch"));
  CHECK(has(page, "\r\n\r\noff"));
  co_await on.sleep(30_s);
  CHECK_EQ(on.net.told().back(), "serving on http://lamp.local:8080/porch");
  on.stop();
}

TEST_CASE("web server: a name that gets no memory at any step does not end it, and comes later") {
  const web::found_as lamp("lamp"); // its text takes a block, which is not refused
  for (const std::size_t count : {std::size_t{1}, std::size_t{refuse_nth::every_later}}) {
    bool more = true;
    std::size_t n = 1;
    for (; more; ++n) {
      REQUIRE(n < too_many_steps);
      seen all;
      short_scene<refused_block> at("", all, n, count);
      at.net.leave(net::testing::made_up_link::cable);
      play(at, gets_a_name, web::from_everywhere{}, lamp);
      more = at.shortage.reached;
    }
    CHECK(n > 5);
  }
}

TEST_CASE("web server: a machine without memory for the server is an exception, not a panic") {
  bool more = true;
  int thrown = 0;
  for (std::size_t n = 1; more; ++n) {
    REQUIRE(n < too_many_steps);
    made_up_network net;
    house home;
    io::cancel_source stop;
    stop.request_cancel();
    refused_block shortage{n, 1};
    shortage.begin();
    try {
      net::run(net, [&](auto& on) { return web::serve<noting_api>(on, home, stop.token()); });
    } catch (const vtr::out_of_space&) {
      ++thrown;
    } catch (const std::bad_alloc&) {
      ++thrown;
    }
    shortage.end();
    more = shortage.reached;
  }
  CHECK(thrown >= 2);
}
