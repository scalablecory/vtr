// The eight calls of the shop, and the counters: what each takes and gives stands in its signature.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/time/time.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/routes.hpp>

#include "models.hpp"
#include "services.hpp"
#include "sessions.hpp"
#include "store.hpp"

namespace shop {

template <class T, class... Refusals>
using answer = web::handler_task<web::result<T, Refusals...>>;
using not_available = web::status_of<409, "not_available">;
using wrong_password = web::unauthorized_t<"Bearer", "wrong_email_or_password">;

inline answer<login_answer, wrong_password> login(services& with, login_request asked,
                                                  web::arena& arena) {
  const auto account = co_await store::account_of(with.database, arena, asked.email);
  // An email that nobody has costs the same time, which so tells nobody who is a customer.
  const std::string_view kept = account ? account->password_line : "";
  const auto right = co_await with.passwords.check({.typed = asked.password, .kept = kept});
  if (!right)
    co_return wrong_password{};
  co_return co_await sessions::begin(
      with, arena, {.id = account->id, .name = account->name, .email = asked.email});
}

inline web::handler_task<web::no_content_t> logout(services& with, signed_in me, web::arena&) {
  co_await sessions::end(with, me.token);
  co_return web::no_content();
}

inline customer who_am_i(const signed_in& me) { return me.who; }

inline answer<product_page, web::bad_request_t>
products(services& with, web::required_query<"category", category> in,
         web::query<"after", std::string_view, "0"> after, web::arena& arena) {
  const auto last = behind_id::from_text(after.value);
  if (!last)
    co_return web::bad_request();
  co_return co_await store::products(with.database, arena,
                                     static_cast<std::int32_t>(in.value.value), last->value);
}

inline answer<product, web::not_found_t> look(services& with, id which, web::arena& arena) {
  const auto found = co_await store::product_of(with.database, arena, which.value);
  if (!found)
    co_return web::not_found();
  co_return *found;
}

inline answer<web::created_with<order>, not_available>
place(services& with, signed_in me, order_request wanted, web::arena& arena) {
  auto placed = co_await store::place(with.database, arena, me.who.id, wanted);
  if (!placed)
    co_return not_available{};
  const auto location = arena.copy("/orders/" + std::to_string(placed->id));
  if (!location)
    raise<out_of_space>();
  co_return web::created(std::move(*placed), *location);
}

inline web::handler_task<order_list> my_orders(services& with, signed_in me, web::arena&) {
  co_return co_await store::orders(with.database, me.who.id);
}

inline answer<order, web::not_found_t> my_order(services& with, signed_in me, id which,
                                                web::arena& arena) {
  auto found = co_await store::order_of(with.database, arena, which.value, me.who.id);
  if (!found)
    co_return web::not_found();
  co_return std::move(*found);
}

inline counters count(const services& with) {
  const auto ns = [](time::duration time) { return static_cast<std::uint64_t>(time.ns); };
  const auto db = with.database.stats();
  const auto cache = with.sessions.stats();
  return {
      .postgres = {db.connections, db.behind, db.waited, ns(db.waited_for)},
      .memcached = {cache.connected ? 1u : 0u, cache.behind, cache.waited, ns(cache.waited_for)},
      .busy_ns = {}};
}

using small = web::json_limit<16 * 1024>;

struct api
    : web::routes<web::post<"/login", login, small>, web::get<"/counters", count>,
                  web::group<"", web::filter<who_asks>, web::post<"/logout", logout>,
                             web::get<"/me", who_am_i>, web::get<"/products", products>,
                             web::get<"/products/{id}", look>, web::post<"/orders", place, small>,
                             web::get<"/orders", my_orders>, web::get<"/orders/{id}", my_order>>> {
};

} // namespace shop
