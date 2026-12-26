// The name servers that routers tell of in their advertisements, each for as long as it is good
// (RFC 8106 5.1, 6.2). The stack passes them on and keeps none.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/detail/address_waits.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

class router_servers : exec::timer {
public:
  // Pulses `changed` when a server comes or goes, also when its time is over. Both must
  // outlive this.
  router_servers(exec::executor& loop, sync::event& changed) noexcept
      : loop_(&loop), changed_(&changed) {
    on_fire = [](exec::timer* self) noexcept { static_cast<router_servers*>(self)->expire(); };
  }
  router_servers(const router_servers&) = delete;
  router_servers& operator=(const router_servers&) = delete;
  ~router_servers() { loop_->disarm(*this); }

  // From when on it tells of the end of a server's time: a timer, which an event loop that waits
  // for all that is due would wait for, for days. clear() ends that.
  void watch() noexcept {
    watching_ = true;
    expire();
  }
  // A router told of `servers` for `seconds` from now: 0 takes them back, 0xffffffff is for
  // ever. With no place left, the one whose time is over first makes room (6.2). A router names
  // the best first, so what is too many in one message is left out at its end.
  void told(std::span<const io::ipv6_address> servers, std::uint32_t seconds) noexcept {
    const time::instant until =
        seconds == 0xffffffffu ? time::instant::max() : loop_->now() + time::seconds(seconds);
    const std::size_t taken =
        seconds == 0 ? servers.size() : std::min(servers.size(), places_.size());
    for (const io::ipv6_address& server : servers.first(taken)) {
      auto place = std::ranges::find(places_, server, &entry::server);
      if (seconds == 0) {
        if (place != places_.end())
          *place = {};
        continue;
      }
      if (place == places_.end())
        place = std::ranges::min_element(places_, {}, &entry::until);
      *place = {server, until};
    }
    expire();
  }
  void forget() noexcept {
    places_ = {};
    expire();
  }
  void clear() noexcept {
    watching_ = false;
    places_ = {};
    expire();
  }
  void add_to(name_server_list<io::ipv6_address>& list) const noexcept {
    for (const entry& each : places_)
      if (each.until > loop_->now())
        list.add(each.server);
  }

private:
  struct entry {
    io::ipv6_address server{};
    time::instant until{}; // 0: the place is free, which is the first to be taken
  };
  // Lets go of what is over, and wakes itself for the next.
  void expire() noexcept {
    time::instant next = time::instant::max();
    for (entry& each : places_) {
      if (each.until <= loop_->now())
        each = {};
      else
        next = std::min(next, each.until);
    }
    loop_->disarm(*this);
    if (watching_ && next != time::instant::max())
      loop_->arm(*this, next);
    wake_all(*changed_);
  }

  exec::executor* loop_;
  sync::event* changed_;
  std::array<entry, name_server_list<io::ipv6_address>::most> places_{};
  bool watching_ = false; // between watch() and clear()
};

} // namespace vtr::net::detail
