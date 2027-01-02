// A connection that ends by itself (decision 0240 item 7): for a program with nobody above the
// connection to count the time. It costs a deadline and a flag more than `connection`, which
// has neither these calls nor their branches.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/tcp/packet.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/time/time.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// `connection`'s calls, and two more: give_up_at and close. It is no `connection` to the outside,
// so that no reference can go around the limit. `orphan` is not here: `close` replaces it.
class limited_connection : private connection {
public:
  using connection::cc_type;

  // As connection::reset. No limit is set after it.
  void reset(buffer_pool& rx, std::span<std::byte> tx, const config& cfg,
             challenge_limiter* limiter = nullptr) noexcept {
    connection::reset(rx, tx, cfg, limiter);
    limit_ = time::instant::max();
    closing_ = false;
  }

  // Aborts the connection at `when`, in whatever state it is, unless it has ended by then: it is
  // finished, or in TIME-WAIT. Of several limits the earliest stands, close()'s included; only
  // reset() takes one back. An aborted connection says connection_aborted.
  void give_up_at(time::instant when) noexcept { limit_ = std::min(limit_, when); }

  // The program is done: what it wrote still goes out, what the peer still says is read and
  // dropped, and the connection ends when both sides have, or by give_up_at(now + limit). Calling
  // it again changes nothing, so it may be called at every packet.
  void close(time::instant now, time::duration limit) noexcept {
    give_up_at(now + limit);
    if (std::exchange(closing_, true))
      return;
    take_sunk(); // a reader that waited gets nothing more
    shutdown_write();
    drop_received();
  }
  [[nodiscard]] bool closing() const noexcept { return closing_; } // close() was called

  void on_segment(const segment& in, time::instant now) noexcept {
    connection::on_segment(in, now);
    if (closing_)
      drop_received();
  }
  void on_timer(time::instant now) noexcept {
    connection::on_timer(now);
    if (now >= limit_ && !reusable())
      connection::abort();
  }
  [[nodiscard]] time::instant next_deadline() const noexcept {
    const time::instant own = connection::next_deadline();
    return reusable() ? own : std::min(own, limit_);
  }

  // The rest is `connection`'s, unchanged.
  using connection::abort;
  using connection::can_write;
  using connection::consume;
  using connection::copy_payload;
  using connection::current;
  using connection::ecn_on;
  using connection::eof;
  using connection::error;
  using connection::established_once;
  using connection::finished;
  using connection::first_readable;
  using connection::gather;
  using connection::mark_urgent;
  using connection::most_unread;
  using connection::next_output;
  using connection::not_sent;
  using connection::offer_sink;
  using connection::on_icmp_error;
  using connection::open_active;
  using connection::open_from_cookie;
  using connection::open_passive;
  using connection::opens_window;
  using connection::push;
  using connection::read;
  using connection::readable_bytes;
  using connection::release;
  using connection::reusable;
  using connection::set_keepalive;
  using connection::set_link_mtu;
  using connection::set_nodelay;
  using connection::set_path_mtu;
  using connection::set_quickack;
  using connection::shutdown_write;
  using connection::stats;
  using connection::sunk;
  using connection::take;
  using connection::take_mss_reduction;
  using connection::take_released;
  using connection::take_sunk;
  using connection::unread;
  using connection::unsent_or_unacked;
  using connection::urgent_offset;
  using connection::writable_bytes;
  using connection::write;
  using connection::write_external;
  using connection::write_shut;

  // For what only reads a connection. Its next_deadline() does not know of the limit: ask this
  // object.
  [[nodiscard]] const connection& view() const noexcept { return *this; }

private:
  void drop_received() noexcept {
    std::byte forgotten[64];
    while (connection::read(forgotten) != 0) {
    }
  }

  time::instant limit_ = time::instant::max(); // when it is aborted; max: never
  bool closing_ = false;                       // close() was called: what comes is dropped
};

// As for a `connection`.
template <class Endpoint>
ip::written write_packet(std::span<std::byte> room, const limited_connection& connection,
                         const outgoing& out, const Endpoint& from, const Endpoint& to,
                         const ip::carriage& how = {}) noexcept {
  return write_packet(room, connection.view(), out, from, to, how);
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
