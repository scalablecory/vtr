// What becomes of the lookups of a machine_resolver whose answers another one reads, when the task
// of that one is destroyed while the answers come: a scenario for a system's own sockets, where the
// system may have taken a datagram for the receive that is gone.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns::testing {

// How the scenario is made up, and what was seen in it.
struct dropped_readers {
  static constexpr int lookups = 18, ports = 6; // of a machine_resolver with one server
  std::size_t at_once = 0;                      // lookups found before anybody asked again
  std::size_t asked_again = 0;                  // questions after that
  std::size_t found = 0;                        // in the end, of the 12 whose tasks live
};

namespace detail {
// A coroutine that its owner may destroy while it waits.
struct dropped {
  struct promise_type : vtr::async_frame {
    dropped get_return_object() {
      return dropped{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    static std::suspend_never initial_suspend() noexcept { return {}; }
    static std::suspend_always final_suspend() noexcept { return {}; }
    static void return_void() noexcept {}
    static void unhandled_exception() { throw; }
  };
  explicit dropped(std::coroutine_handle<promise_type> made) : handle(made) {}
  dropped(dropped&& from) noexcept : handle(std::exchange(from.handle, nullptr)) {}
  dropped& operator=(dropped&&) = delete;
  ~dropped() { drop(); }
  void drop() noexcept {
    if (handle)
      std::exchange(handle, nullptr).destroy();
  }
  std::coroutine_handle<promise_type> handle;
};
template <class Resolver>
dropped look_up(Resolver& names, std::size_t which, std::optional<status>& out) {
  const auto found = co_await names.resolve("n" + std::to_string(which) + ".test", family::ipv4);
  out = found.code;
}
} // namespace detail

// `names` has one server, whose socket `server` is, and asks nothing else meanwhile. The readers go
// `turns` turns of the loop, an executor, after the last answer has left. That the scenario is as
// it says is asserted.
template <class Loop, class Resolver, class Socket>
task<void> drop_the_readers(Loop& loop, Resolver& names, Socket& server, int turns,
                            dropped_readers& out) {
  struct query {
    std::size_t which;
    std::uint16_t id;
    dns::reader::question of;
    typename Socket::endpoint_type from;
    bool reads; // it is the first on its port
  };
  server_script script;
  script.any_other = io::ipv4_address{0xc0000207};
  fixed_buffer_pool<2048, 4> buffers;
  std::vector<query> asked;
  std::vector<std::optional<status>> ends(dropped_readers::lookups);
  std::vector<detail::dropped> tasks;
  const auto found = [&] {
    return static_cast<std::size_t>(std::ranges::count(ends, std::optional(status::ok)));
  };
  const auto read_one = [&](io::completion<io::datagram_info<typename Socket::endpoint_type>> got) {
    if (!got.status)
      return false;
    dns::reader in(got.buffer.bytes());
    const auto header = in.read_header();
    query now{0, header->id, {}, got.status->source, true};
    const bool whole = in.read_question(now.of);
    VTR_ASSERT(whole);
    const std::string name(reinterpret_cast<const char*>(now.of.qname.bytes) + 2,
                           std::size_t{now.of.qname.bytes[0]} - 1);
    now.which = static_cast<std::size_t>(std::stoi(name));
    now.reads = std::ranges::none_of(asked, [&](const query& q) { return q.from == now.from; });
    asked.push_back(now);
    return true;
  };
  for (std::size_t i = 0; i < ends.size(); ++i)
    tasks.push_back(detail::look_up(names, i, ends[i]));
  while (asked.size() < ends.size()) {
    const bool got = read_one(co_await server.receive_from(buffers.try_acquire()));
    VTR_ASSERT(got);
  }
  VTR_ASSERT(std::ranges::count(asked, true, &query::reads) == dropped_readers::ports);

  const auto answer = [&](const query& to) {
    auto bytes = buffers.try_acquire();
    bytes.commit(static_cast<std::uint32_t>(build_reply(script, to.id, to.of, bytes.spare())));
    return server.send_to(std::move(bytes), to.from);
  };
  for (const query& each : asked)
    if (!each.reads)
      (void)co_await answer(each);
  for (int i = 0; i < turns; ++i)
    co_await loop.yield();
  for (const query& each : asked)
    if (each.reads) {
      VTR_ASSERT(!ends[each.which]);
      tasks[each.which].drop();
    }

  (void)co_await loop.sleep_for(time::milliseconds(100));
  out.at_once = found();
  const std::size_t others = ends.size() - dropped_readers::ports;
  while (found() < others) { // whose answer was lost asks again after 2 s
    asked.clear();
    io::cancel_source late;
    typename Loop::deadline end(loop, late, loop.now() + time::seconds(3));
    const bool got = read_one(co_await server.receive_from(buffers.try_acquire(), late.token()));
    if (!got)
      break;
    ++out.asked_again;
    (void)co_await answer(asked.front());
    (void)co_await loop.sleep_for(time::milliseconds(1));
  }
  (void)co_await loop.sleep_for(time::milliseconds(20));
  out.found = found();
}

} // namespace vtr::dns::testing
