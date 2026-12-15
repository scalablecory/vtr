// A JSON API on the router: an item answered as JSON, a posted item read from the body and
// answered 201, and a bad body answered as an RFC 9457 problem naming the bad member. Each
// request is handed to the router as the HTTP server would hand it (no socket here), and
// the answers printed. Exits 1 if any is wrong.
#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/arena.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace json = vtr::json;

namespace {

struct item {
  std::optional<std::uint32_t> id;
  json::bounded<char, 32> name;
  static constexpr auto json = json::fields("id", &item::id, "name", &item::name);
};

struct store {
  item items[4] = {{0, "boot"}, {1, "serve"}};
  std::uint32_t count = 2;
};

web::result<item, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}

web::result<web::created_with<item>, web::insufficient_storage_t> add(store& db, item posted) {
  if (db.count == 4)
    return web::insufficient_storage();
  posted.id = db.count;
  return web::created(db.items[db.count++] = posted);
}

struct api : web::routes<web::get<"/items/{id}", find>, web::post<"/items", add>> {};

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
  web::router<api, store> app(db);

  alignas(64) static std::array<std::byte, vtr::buffer_pool::memory_required(1024, 1)> memory;
  vtr::buffer_pool pool(memory, 1024, 1);
  one_arena arenas;

  struct exchange {
    std::string_view method, target, body;
    std::uint16_t status;
  };
  const exchange script[] = {
      {"GET", "/items/1", "", 200},
      {"POST", "/items", R"({"name":"ship"})", 201},
      {"GET", "/items/2", "", 200},
      {"POST", "/items", R"({"name":3})", 400},
      {"GET", "/items/9", "", 404},
  };
  const vtr::http::field type{"Content-Type", "application/json"};
  int wrong = 0;
  for (const exchange& e : script) {
    vtr::http::request_head head{};
    head.method = e.method;
    head.target = e.target;
    head.fields = &type;
    head.field_count = 1;
    vtr::alloc::owned_arena arena(arenas, arenas.acquire());
    const vtr::http::request rq(
        head, std::as_bytes(std::span<const char>(e.body.data(), e.body.size())), nullptr, &arena);
    vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
    vtr::http::response rs(out);
    app(rq, rs);
    const auto body = out.bytes();
    std::printf("%.*s %.*s -> %u %.*s\n", static_cast<int>(e.method.size()), e.method.data(),
                static_cast<int>(e.target.size()), e.target.data(), rs.status,
                static_cast<int>(body.size()), reinterpret_cast<const char*>(body.data()));
    wrong += rs.status != e.status;
  }
  std::printf("%s\n", wrong == 0 ? "ok" : "WRONG");
  return wrong == 0 ? 0 : 1;
}
