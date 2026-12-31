// A shop on every core of a machine on the simulated host, and its guests, for the tests of a
// channel for each core. A guest hears which core it has met and gets its own words back.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/time/time.hpp>

namespace lanes {

using namespace vtr;
using namespace vtr::literals;

inline constexpr std::uint16_t door_port = 80;
inline constexpr std::size_t text_bytes = 4000; // several frames each way

// Says which core it is, then everything back that the guest says.
task<void> echo(auto guest, char digit) {
  std::vector<std::byte> room(2000);
  room[0] = std::byte(digit);
  try {
    auto first = lease::borrow(room);
    first.commit(1);
    (void)co_await guest.write(std::move(first), {}, io::flush);
    while (true) {
      const auto got = co_await guest.read(lease::borrow(room));
      if (!got.status || *got.status == 0)
        break;
      auto back = lease::borrow(room);
      back.commit(static_cast<std::uint32_t>(*got.status));
      (void)co_await guest.write(std::move(back), {}, io::flush);
    }
    guest.shutdown_write();
  } catch (const failure&) { // the guest is gone
  }
}
task<void> serve(auto& net) {
  auto door = net.listen({io::ipv6_address::any(), door_port});
  while (auto guest = co_await door.accept(net.core().stop()))
    net.loop().spawn(echo(std::move(*guest), static_cast<char>('0' + net.core().index())));
}

// One visit: the core that answered, or '-' when what came back is not what was said, whole and in
// order.
inline task<char> visit(net::stack& from, io::ipv4_address at, std::uint8_t mark) {
  std::vector<std::byte> said(text_bytes);
  for (std::size_t i = 0; i < said.size(); ++i)
    said[i] = static_cast<std::byte>(i * 7 + mark);
  try {
    auto line = co_await from.tcp6_connect(io::ipv6_endpoint(io::ipv4_endpoint(at, door_port)));
    if (!line)
      co_return '-';
    std::vector<std::byte> room(2000), heard;
    auto out = lease::borrow(said);
    out.commit(static_cast<std::uint32_t>(said.size()));
    (void)co_await line->write(std::move(out), {}, io::flush);
    line->shutdown_write();
    while (true) {
      const auto got = co_await line->read(lease::borrow(room));
      if (!got.status || *got.status == 0)
        break;
      heard.insert(heard.end(), room.begin(),
                   room.begin() + static_cast<std::ptrdiff_t>(*got.status));
    }
    if (heard.size() != said.size() + 1 || !std::equal(said.begin(), said.end(), heard.begin() + 1))
      co_return '-';
    co_return std::to_integer<char>(heard[0]);
  } catch (const failure&) { // refused, or cut off
    co_return '-';
  }
}
inline task<std::string> who_answers(net::stack& from, io::ipv4_address at, int times) {
  std::string who;
  for (int i = 0; i < times; ++i) {
    const char one = co_await visit(from, at, static_cast<std::uint8_t>(i));
    who += one;
  }
  co_return who;
}
// Each of so many cores, and never nobody.
inline std::string cores_of(const std::string& who) {
  const std::set<char> each(who.begin(), who.end());
  return {each.begin(), each.end()};
}
inline std::string all_of(std::size_t cores) { return std::string("01234567").substr(0, cores); }

using shared_address = sync::guarded<std::optional<io::ipv4_address>>;

// Serves until the machine's switch, which is for good, or `closes`. Core 0 says at which address.
struct shop {
  shared_address own;
  std::atomic<int> ended = 0;
  std::atomic<bool> closes = false;
};
task<void> run_shop(auto& net, shared_address& own, std::atomic<int>& ended,
                    std::atomic<bool>& closes) {
  if (net.core().index() == 0)
    net.loop().spawn([](auto& on, shared_address& to, std::atomic<bool>& end) -> task<void> {
      while (!on.core().stop().requested()) {
        const auto now = on.own_address();
        to.with([&](auto& mine) { mine = now ? std::optional(now->v4()) : std::nullopt; });
        if (end)
          on.core().end_all();
        (void)co_await on.loop().sleep_for(500_ms, on.core().stop());
      }
    }(net, own, closes));
  co_await serve(net);
  ++ended;
}
inline io::ipv4_address address_of(shop& it) {
  return it.own.with([](const auto& now) { return now.value_or(io::ipv4_address{}); });
}
template <net::many_core_board Board>
void open_shop(Board& board, shop& it) {
  net::run_on_every_core(
      board, {.hostname = "pc"},
      [](auto& net, shared_address& own, std::atomic<int>& ended, std::atomic<bool>& closes) {
        return run_shop(net, own, ended, closes);
      },
      it.own, it.ended, it.closes);
}

} // namespace lanes
