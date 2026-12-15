// The JSON binding's two halves through the router: a GET answering a described item
// (written into the response buffer) and a POST reading one from a body (decoded, then
// answered 201 with it), one request per operation.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/arena.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace json = vtr::json;

namespace {

struct item {
  std::optional<std::uint32_t> id;
  json::bounded<char, 32> name;
  double price = 0;
  bool stocked = false;
  static constexpr auto json = json::fields("id", &item::id, "name", &item::name, "price",
                                            &item::price, "stocked", &item::stocked);
};

struct store {
  item kept{7, "a serving of the benchmark", 12.5, true};
};

item find(store& db) { return db.kept; }
web::created_with<item> add(store& db, item posted) {
  posted.id = 8;
  db.kept.stocked = posted.stocked;
  return web::created(posted);
}

struct api : web::routes<web::get<"/item", find>, web::post<"/items", add>> {};

struct one_arena {
  using arena_type = vtr::alloc::span_arena;
  arena_type* acquire() noexcept {
    arena.reset();
    return &arena;
  }
  void release(arena_type*) noexcept {}
  alignas(16) std::array<std::byte, 1024> room{};
  arena_type arena{room};
};

struct state {
  store db;
  web::router<api, store> app{db};
  alignas(64) std::array<std::byte, vtr::buffer_pool::memory_required(2048, 1)> memory{};
  vtr::buffer_pool pool{memory, 2048, 1};
  one_arena arenas;
  vtr::http::field type{"Content-Type", "application/json"};

  std::uint16_t send(std::string_view method, std::string_view target, std::string_view body) {
    vtr::http::request_head head{};
    head.method = method;
    head.target = target;
    head.fields = &type;
    head.field_count = 1;
    vtr::alloc::owned_arena arena(arenas, arenas.acquire());
    const vtr::http::request rq(
        head, std::as_bytes(std::span<const char>(body.data(), body.size())), nullptr, &arena);
    vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
    vtr::http::response rs(out);
    app(rq, rs);
    return rs.status;
  }
};

state& the_state() {
  static state s;
  return s;
}

constexpr std::string_view posted =
    "{\"name\":\"a posted item\",\"price\":3.25,\"stocked\":false,\"extra\":[1,2,3]}";

} // namespace

BENCHMARK("web-json: GET a described item, written as JSON (ns per request)", n) {
  for (std::size_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(the_state().send("GET", "/item", {}));
}

BENCHMARK("web-json: POST an item read from a JSON body, answered 201 (ns per request)", n) {
  for (std::size_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(the_state().send("POST", "/items", posted));
}

VTR_BENCH_MAIN
