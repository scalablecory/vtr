// A REST table on the router: a hello route, a collection with a query parameter, an item
// by id that may be missing, a controller under a prefix, and a captureless lambda. Each
// request is handed to the router as the HTTP server would hand it (no socket here: see
// http's examples for serving), and the answers printed. Exits 1 if any is wrong.
#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/allocators/arena.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
using std::string_view_literals::operator""sv;

namespace {

struct store {
  std::string_view titles[3] = {"boot", "serve", "ship"};
};

std::string_view hello() { return "Hello from vtr!\n"; }

std::string_view list(store& db, web::query<"limit", std::uint32_t, 3> limit) {
  return limit.value >= 2 ? db.titles[1] : db.titles[0];
}

web::result<std::string_view, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id >= 1 && id <= 3)
    return db.titles[id - 1];
  return web::not_found();
}

// A controller: its state and its routes together.
struct counter {
  unsigned hits = 0;
  std::string_view hit() {
    ++hits;
    return "hit\n";
  }
  using routes = web::group<"/counter", web::post<"/hit", &counter::hit>>;
};

// A captureless lambda as a handler.
using ping = web::get<"/ping", [] { return "pong\n"; }>;

// A struct rather than an alias: the router's functions are named after it, not after
// every route (the README's compile-time table).
struct api : web::routes<web::get<"/", hello>, web::get<"/todos", list>,
                         web::get<"/todos/{id}", find>, counter::routes, ping> {};

// One arena per request, rewound each time (a server takes them from its arena source).
struct one_arena {
  using arena_type = vtr::alloc::span_arena;
  arena_type* acquire() noexcept {
    arena.reset();
    return &arena;
  }
  void release(arena_type*) noexcept {}
  alignas(16) std::array<std::byte, 512> room{};
  arena_type arena{room};
};

} // namespace

int main() {
  store db;
  counter hits;
  web::router<api, store, counter> app(db, hits);

  alignas(64) static std::array<std::byte, vtr::buffer_pool::memory_required(1024, 1)> memory;
  vtr::buffer_pool pool(memory, 1024, 1);
  one_arena arenas;

  struct exchange {
    std::string_view method, target;
    std::uint16_t status;
  };
  const exchange script[] = {
      {"GET", "/", 200},
      {"GET", "/todos?limit=2", 200},
      {"GET", "/todos/3", 200},
      {"GET", "/todos/9", 404},
      {"GET", "/todos/x", 404},
      {"DELETE", "/todos/1", 405},
      {"POST", "/counter/hit", 200},
      {"GET", "/ping", 200},
  };
  int wrong = 0;
  for (const exchange& e : script) {
    vtr::http::request_head head{};
    head.method = e.method;
    head.target = e.target;
    vtr::alloc::owned_arena arena(arenas, arenas.acquire());
    const vtr::http::request rq(head, {}, nullptr, &arena);
    vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
    vtr::http::response rs(out);
    app(rq, rs);
    const auto body = out.bytes();
    std::printf("%.*s %.*s -> %u %.*s", static_cast<int>(e.method.size()), e.method.data(),
                static_cast<int>(e.target.size()), e.target.data(), rs.status,
                static_cast<int>(body.size()), reinterpret_cast<const char*>(body.data()));
    if (body.empty() || body.back() != std::byte{'\n'})
      std::printf("\n");
    wrong += rs.status != e.status;
  }
  wrong += hits.hits != 1;
  std::printf("%s\n", wrong == 0 ? "ok" : "WRONG");
  return wrong == 0 ? 0 : 1;
}
