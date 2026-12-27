// How a program asks its neighbors for the address of a name, on every link at once: the part of
// machine_name (machine_name.hpp) that needs no run().
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/mdns/answer.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/neighbors/name_state.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// The groups to which a link's messages go, by family.
constexpr io::ipv6_endpoint group_of(const link_info& link) noexcept {
  return link.ipv4.is_any() ? io::ipv6_endpoint(mdns::group6, mdns::port)
                            : io::ipv6_endpoint(io::ipv6_address::mapped(mdns::group), mdns::port);
}

// One search. It lives in the frame of find_neighbor, whose tasks it starts.
template <class Network, alloc::allocator Pages>
class search {
public:
  search(Network& net, neighborhood_of<Network>& around, const dns::name& wanted, Pages pages)
      : loop_(&net.loop()), around_(&around), wanted_(wanted), pool_(2048, pages) {}

  [[nodiscard]] const std::optional<io::ipv4_address>& found() const noexcept { return found_; }

  // Asks on the links that there are now, until somebody answers or they are others.
  task<void> on_these_links(exec::open_scope& scope) {
    std::array<link_info, max_links> links{};
    const std::size_t count = std::min(around_->links(links), links.size());
    for (std::size_t i = 0; i < count; ++i)
      scope.start(on_link(links[i], scope));
    (void)co_await around_->changed(scope.token());
    scope.cancel();
  }

private:
  // Now, a second later, and then with pauses that double (RFC 6762 5.2), from a port of its own
  // so that the answers come to it alone (5.1, 6.7).
  task<void> on_link(link_info link, exec::open_scope& scope) {
    const io::cancel_token stop = scope.token();
    time::duration pause = time::seconds(1);
    try {
      auto socket = around_->ask(link.number);
      while (!stop.requested()) {
        const time::instant end = loop_->now() + pause;
        if (vtr::lease question = pool_.try_acquire(); !question.empty()) {
          dns::writer w(question.spare());
          w.write_header({.qdcount = 1});
          w.write_question(wanted_, dns::type_a, dns::class_in);
          question.commit(static_cast<std::uint32_t>(w.size()));
          const auto sent = co_await socket.send_to(std::move(question), group_of(link), stop);
          if (sent.status)
            pause = std::min(pause * 2, time::seconds(3600));
        }
        while (loop_->now() < end && !stop.requested()) {
          vtr::lease buffer = pool_.try_acquire();
          if (buffer.empty())
            break;
          io::linked_cancel_source late(stop);
          exec::executor::deadline timer(*loop_, late.source(), end);
          const auto got = co_await socket.receive_from(std::move(buffer), late.token());
          if (!got.status)
            break;
          const io::ipv6_endpoint from = got.status->source;
          if (from.port() != mdns::port || !link.reaches(from.address())) // (11)
            continue;
          if (const auto address = mdns::address_in(got.buffer.bytes(), wanted_)) {
            found_ = found_ ? found_ : address;
            scope.cancel();
            co_return;
          }
        }
        // The pause is over; or a receive fails, and that is waited out.
        (void)co_await loop_->sleep_until(end, stop);
      }
    } catch (const vtr::failure&) {
      // No socket there, or it broke: the other links go on, and a change starts all anew.
    }
  }

  exec::executor* loop_;
  neighborhood_of<Network>* around_;
  dns::name wanted_;
  std::optional<io::ipv4_address> found_;
  paged_buffer_pool<Pages> pool_;
};

// The address of `wanted` from whoever answers first, on any link, until `stop`; then `canceled`.
template <class Network, alloc::allocator Pages>
task<io::outcome<io::ipv4_address>> find_neighbor(Network& net, link_choice choice, Pages pages,
                                                  dns::name wanted, io::cancel_token stop) {
  auto around = net.neighborhood(choice);
  search<Network, Pages> looking(net, around, wanted, pages);
  while (!stop.requested()) {
    const time::instant next = net.loop().now() + time::seconds(1);
    co_await exec::with_scope(
        stop, [&](exec::open_scope& scope) { return looking.on_these_links(scope); });
    if (looking.found())
      co_return *looking.found();
    // The links changed. No question follows another within a second, however often they do (5.2).
    (void)co_await net.loop().sleep_until(next, stop);
  }
  co_return std::unexpected(io::error::canceled);
}

} // namespace vtr::net::detail
