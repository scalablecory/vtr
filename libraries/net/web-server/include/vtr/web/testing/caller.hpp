// Calls your API in a test, as a client does, over a network that the test makes up
// (vtr/net/testing/made_up_network.hpp, of network-testing):
//
//   net::testing::made_up_network net;
//   house home;
//   auto lamp = web::testing::caller<lamp_api>(net, home);
//   CHECK_EQ(lamp.put("/porch/on").status, 204);
//   CHECK(home.porch);
//   CHECK_EQ(lamp.get("/porch").body, "on\n");
//
// Each call starts web::serve with what the caller was made with, sends one request, waits for
// the answer and ends the server: no port of the system is used, and nothing has to be awaited.
// Your objects stay from call to call. Waiting takes none of the test's time, for the network's
// is made up. What several clients do at once is a test over web::serve itself.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/client.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/serve.hpp>

namespace vtr::web::testing {

// A field of a request, beside those that every request has.
struct sent_field {
  std::string_view name, value;
};

// What the server answered (`answer` is what web-json's `ask` gives, without a server).
struct served_answer {
  int status = 0; // 0: it closed the connection without one
  std::vector<std::pair<std::string, std::string>> fields;
  std::string body;
  bool whole = false; // the body came to its end

  // The value of a field, whatever the case of its name; empty when there is none.
  [[nodiscard]] std::string_view field(std::string_view name) const noexcept {
    for (const auto& [its, value] : fields)
      if (http::iequal(its, name))
        return value;
    return {};
  }
};

// What `caller` below returns. It keeps references to the network and to your objects.
template <class Api, net::network Network, class... Args>
class api_caller {
public:
  explicit api_caller(Network& net, Args&&... args)
      : net_(&net), args_(std::forward<Args>(args)...) {}

  // Each throws what web::serve does before it serves.
  served_answer get(std::string_view target, std::initializer_list<sent_field> fields = {}) {
    return ask("GET", target, {}, fields);
  }
  served_answer put(std::string_view target, std::string_view body = {},
                    std::initializer_list<sent_field> fields = {}) {
    return ask("PUT", target, body, fields);
  }
  served_answer post(std::string_view target, std::string_view body = {},
                     std::initializer_list<sent_field> fields = {}) {
    return ask("POST", target, body, fields);
  }
  served_answer ask(std::string_view method, std::string_view target, std::string_view body = {},
                    std::initializer_list<sent_field> fields = {}) {
    return run({method, target, body, fields, time::seconds(24 * 3600)});
  }
  // What an events stream, or another answer without an end, sends in that time.
  served_answer listen(std::string_view target, time::duration how_long) {
    return run({"GET", target, {}, {}, how_long});
  }

  // What the server told its user: which handler failed, and with what.
  [[nodiscard]] const std::vector<std::string>& told() const noexcept { return told_; }

private:
  struct request {
    std::string_view method, target, body;
    std::initializer_list<sent_field> fields;
    time::duration patience; // for the whole body
  };
  struct hears {
    std::vector<std::string>* told;
    void operator()(std::string_view line) const noexcept {
      if (!line.starts_with("serving on ")) // once for each call
        told->emplace_back(line);
    }
  };

  // Where it is served, as the arguments say.
  static std::uint16_t port_in(const web::port& given) noexcept { return given.number; }
  template <class Other>
  static std::uint16_t port_in(const Other&) noexcept {
    return 0;
  }
  [[nodiscard]] std::uint16_t port() const noexcept {
    const auto sum =
        std::apply([](const auto&... each) { return (0 + ... + port_in(each)); }, args_);
    return sum == 0 ? web::port{}.number : static_cast<std::uint16_t>(sum);
  }

  served_answer run(const request& what) {
    served_answer out;
    net::run(*net_, [&](Network& on) { return both(on, what, out); });
    return out;
  }
  task<void> both(Network& on, const request& what, served_answer& out) {
    io::cancel_source stop;
    // First the server, which listens before it waits for anything.
    co_await when_all(serve(on, stop.token()), call(on, what, out, stop));
  }
  task<void> serve(Network& on, io::cancel_token stop) {
    return std::apply(
        [&](auto&... each) {
          return web::serve<Api>(on, each..., web::tells{hears{&told_}}, stop);
        },
        args_);
  }
  task<void> call(Network& on, const request& what, served_answer& out, io::cancel_source& stop) {
    const struct at_the_end { // however it ends, for the server is waited for
      io::cancel_source& stop;
      ~at_the_end() { stop.request_cancel(); }
    } ends{stop};
    auto connected = co_await on.connect({web::detail::loopback, port()}, {});
    io::legacy_stream<typename Network::stream_type> stream(std::move(*connected));
    paged_buffer_pool<> buffers{2 * most_of_a_head}; // a request's head lies before its body
    http::client_config config;
    config.max_request_head = most_of_a_head;
    config.lim.max_head = most_of_a_head;
    config.read_timeout = config.head_timeout = time::seconds(24 * 3600);
    config.body_timeout = what.patience;
    http::client_stats stats;
    http::client client(stream, on.loop(), buffers, config, stats);
    alloc::arena_memory pages;
    alloc::arena heads(pages);
    bool good = client.begin(what.method, what.target, "localhost");
    for (const sent_field& each : what.fields)
      good = good && client.add_field(each.name, each.value);
    if (!what.body.empty())
      good = good && client.set_content_length(what.body.size());
    VTR_ASSERT(good && "web::testing::caller: no method, target or field that HTTP has");
    // The server may answer, and stop reading, before it has all of a body.
    if (!what.body.empty())
      (void)co_await client.write(what.body);
    (void)co_await client.finish();
    const auto head = co_await client.receive(heads);
    if (!head)
      co_return;
    out.status = (*head)->status;
    for (const http::field& each : (*head)->all_fields())
      out.fields.emplace_back(each.name, each.value);
    while (true) {
      const auto piece = co_await client.read();
      if (!piece)
        co_return;
      if (piece->empty())
        break;
      out.body.append(reinterpret_cast<const char*>(piece->data()), piece->size());
    }
    out.whole = true;
  }

  static constexpr std::uint32_t most_of_a_head = 65536;
  Network* net_;
  std::tuple<Args...> args_;
  std::vector<std::string> told_;
};

// Calls `Api`, served with these arguments: web::serve's (vtr/web/serve.hpp), your objects and
// options, without web::tells and a token, for the caller has its own. Network and objects
// outlive it. A web::port{0} is not for it.
template <class Api, net::network Network, class... Args>
[[nodiscard]] auto caller(Network& net, Args&&... args) {
  return api_caller<Api, Network, Args...>(net, std::forward<Args>(args)...);
}

} // namespace vtr::web::testing
