// Asks the house's API without a network: each request goes to the router by a call.
#include "house.hpp"
#include <cstddef>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/router.hpp>

// guide: ask
struct reply {
  int status = 0;
  std::string body;
};

template <class App>
reply ask(App& app, std::string_view method, std::string_view target, std::string_view json) {
  static vtr::fixed_buffer_pool<4096, 1> buffers;
  auto arena = vtr::alloc::arena_from(vtr::alloc::default_heap);
  const vtr::http::field type{"Content-Type", "application/json"};
  vtr::http::request_head head{};
  head.method = method;
  head.target = target;
  head.fields = &type;
  head.field_count = 1;
  const vtr::http::request request(head, std::as_bytes(std::span(json)), nullptr, arena);
  vtr::lease buffer = buffers.try_acquire(vtr::http::response::header_room);
  vtr::http::response response(buffer);
  app(request, response);
  const auto body = buffer.bytes();
  return {response.status, std::string(reinterpret_cast<const char*>(body.data()), body.size())};
}
// guide: end

// guide: checks
int main() {
  house home;
  web::router<house_api, house> app(home);
  int wrong = 0;
  const auto expect = [&](const reply& got, int status, std::string_view body) {
    if (got.status == status && got.body == body)
      return;
    ++wrong;
    std::println("wanted {} {}\n   got {} {}", status, body, got.status, got.body);
  };
  expect(ask(app, "GET", "/rooms", ""), 200, "[]");
  expect(ask(app, "POST", "/rooms", R"({"name":"attic","wanted":16})"), 201,
         R"({"id":0,"name":"attic","wanted":16})");
  for (int i = 1; i < 8; ++i)
    ask(app, "POST", "/rooms", R"({"name":"cell","wanted":12})");
  expect(ask(app, "POST", "/rooms", R"({"name":"one too many","wanted":12})"), 507,
         "Server Error\n");
  expect(ask(app, "POST", "/rooms", R"({"name":"hall"})"), 400,
         R"({"title":"Bad Request","status":400,"detail":"required member missing",)"
         R"("pointer":"/wanted"})");
  home.rooms[3].measured = 11.75; // what a sensor said
  expect(ask(app, "GET", "/rooms/3", ""), 200,
         R"({"id":3,"name":"cell","wanted":12,"measured":11.75})");
  expect(ask(app, "PUT", "/rooms/3", R"({"name":"","wanted":12})"), 422, "Unprocessable Content\n");
  std::println("{} wrong", wrong);
  return wrong == 0 ? 0 : 1;
}
// guide: end
