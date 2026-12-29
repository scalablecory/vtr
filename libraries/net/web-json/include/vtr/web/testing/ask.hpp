// Asks a router without a network or a server, for a test or a first program: the request goes
// to it by a call, and the answer comes back as text.
//
//   web::router<house_api, house> app(home);
//   const auto got = web::testing::ask(app, "PUT", "/rooms/0", R"({"wanted": 21})");
//   CHECK_EQ(got.status, 200);
//
// Hosted: everything here is on the heap. What it leaves out is the server: a body's
// `max_body`, timeouts, `Date` and the heads as they are sent.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/arena_from.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>

namespace vtr::web::testing {

// What a router answered.
struct answer {
  int status = 0;
  std::string body;
  std::string content_type;
  std::string location; // where the new one is, after `web::created(value, location)`
};

// What `ask` says of the request beside its method, target and body.
struct ask_options {
  std::string_view host = "localhost";                // as web::host sees it
  std::string_view content_type = "application/json"; // "" for none
  // The Authorization field, "Bearer ..." for a filter that asks who it is; "" for none.
  std::string_view authorization = "";
};

namespace ask_detail {
template <class Guards>
inline constexpr bool a_filter_waits = false;
template <class... Guards>
inline constexpr bool a_filter_waits<web::detail::type_list<Guards...>> =
    (web::detail::is_handler_task<typename Guards::traits::result>::value || ...);
template <class App>
inline constexpr bool answers_later = false;
template <class Table, class... State>
inline constexpr bool answers_later<router<Table, State...>> =
    web::detail::table<Table>::coroutines ||
    a_filter_waits<typename web::detail::table<Table>::guards>;

// The rest of an answer that a router with filters gives when it is awaited. Nothing in it
// waits, so it is over when its start returns.
inline task<void> finish(pulled_response rest, bool& done, std::exception_ptr& thrown) {
  try {
    co_await rest;
  } catch (...) { // the handler's or a filter's: ask() throws it to its caller
    thrown = std::current_exception();
  }
  done = true;
}
} // namespace ask_detail

// The most an answer may have, its head's room aside; a longer one is a 500 without a body, as
// from a server that has no further buffer.
inline constexpr std::uint32_t most_answer = 64 * 1024;

// What `app` answers to a request with this body, which is said to be JSON unless `how` says
// otherwise. `target` is a path, with its query. Throws what the handler throws, which a server
// would answer with a 500.
template <class App>
[[nodiscard]] answer ask(App& app, std::string_view method, std::string_view target,
                         std::string_view body = {}, const ask_options& how = {}) {
  static_assert(!ask_detail::answers_later<App>,
                "web::testing::ask: a handler or filter of this table is a coroutine, whose answer "
                "needs an executor to come; ask it through a server");
  constexpr std::uint32_t buffer_size = most_answer + http::response::header_room;
  std::vector<std::byte> memory(buffer_pool::memory_required(buffer_size, 1));
  buffer_pool buffers(memory, buffer_size, 1);
  auto arena = alloc::arena_from(alloc::default_heap);
  // The body in a block of its own size, so that a read past it is seen by a sanitizer.
  std::vector<std::byte> sent(body.size());
  if (!body.empty())
    std::memcpy(sent.data(), body.data(), body.size());
  std::vector<http::field> fields;
  if (!how.content_type.empty())
    fields.push_back({"Content-Type", how.content_type});
  if (!how.authorization.empty())
    fields.push_back({"Authorization", how.authorization});
  http::request_head head{};
  head.method = method;
  head.target = target;
  head.host = how.host;
  head.fields = fields.data();
  head.field_count = static_cast<std::uint32_t>(fields.size());
  const http::request request(head, sent, nullptr, arena);
  lease buffer = buffers.try_acquire(http::response::header_room);
  http::response response(buffer);
  if constexpr (std::same_as<decltype(app(request, response)), pulled_response>) {
    bool done = false;
    std::exception_ptr thrown;
    const bool started = start_detached(ask_detail::finish(app(request, response), done, thrown));
    VTR_ASSERT(started && done);
    if (thrown)
      std::rethrow_exception(thrown);
  } else {
    app(request, response);
  }
  const auto bytes = buffer.bytes();
  std::string_view location;
  for (const http::field& added : response.added())
    if (added.name == "Location") // as web::created writes it
      location = added.value;
  return {response.status, std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
          std::string(response.content_type), std::string(location)};
}

} // namespace vtr::web::testing
