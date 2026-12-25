// The event log's connections, and the request ends that wait for their responses to go out
// (decision 0244, amendment A1): a server connection is an operation from its accept to its
// close, the parent of its handshake and of its requests, and a request answered on a
// transport that can tell when its bytes are handed to the device (the native stack's TCP:
// net::tcp_stream::watch_sends) ends when the last byte of its response is, not when the
// handler's answer is queued in the stream. One that waits for that (a send window or
// congestion window full, the device's queue full) says "sending" meanwhile. A transport that
// cannot tell (a Linux socket, whose kernel holds its queue) ends the request at once, when
// the answer is written.
//
//   connection_watch    one connection's record, in its task's frame (https_server's run_*):
//                       its operation, its requests' count, the watch it sets on its
//                       transport and the ends it holds. logged_handler reaches it through a
//                       copy of itself made for the connection (with_connection).
//   held_request        one held end: the request's operation and what its end repeats (the
//                       fitted request line and the status), from a page-backed pool.
//   deliveries<Events>  the event log's (host_events'): the pool, and the ends' bookkeeping.
//
// Which bytes are the response's: the HTTP/1.1 server tells when it has written a response
// whole (http::connection's response_written hook, through logged_handler), and the end's
// target is the transport's written mark then. A connection sets its transport's watch while
// it holds an armed end and unsets it when it holds none: the transport calls it after each
// change it processes (an acknowledgment that opens the window, a retried output), so the end
// comes at the change that sends the target's byte, and nothing runs while no end is held
// (no task, no timer). Only connections whose server tells (connection_watch::
// responses_told: HTTP/1.1, over TCP or TLS) hold ends; an HTTP/2 request ends when its
// answer is queued. A connection that closes ends its held requests then, and a pool that
// refuses a record ends the request at once. Everything runs on the host's core.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/io/address.hpp>
#include <vtr/log/record.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// A transport's sequence marks (net::tcp_stream::marks): the bytes written so far are sent
// once `sent` reaches this `written`, acknowledged once `acknowledged` does (serial
// comparison, modulo 2^32).
struct send_marks {
  std::uint32_t written = 0;
  std::uint32_t sent = 0;
  std::uint32_t acknowledged = 0;
};

// Whether mark `now` is at or past `target` (RFC 1982's serial comparison, as TCP's sequence
// numbers compare).
[[nodiscard]] constexpr bool mark_reached(std::uint32_t now, std::uint32_t target) noexcept {
  return static_cast<std::int32_t>(now - target) >= 0;
}

// A transport's marks (an optional of its own marks type) as send_marks.
template <class Marks>
[[nodiscard]] constexpr std::optional<send_marks>
marks_of(const std::optional<Marks>& got) noexcept {
  if (!got)
    return std::nullopt;
  return send_marks{.written = got->written, .sent = got->sent, .acknowledged = got->acknowledged};
}

// One request end held until its response is sent (the header comment). Owns its slot
// (`self`); deliveries gives it back.
struct held_request {
  pool_ptr<held_request> self;  // this record's slot, moved in after the acquire
  held_request* next = nullptr; // the connection's next held end (newest first)
  operation_parts op{};         // the request's operation
  io::ipv6_address peer{};      // the request's peer, as its end names it
  std::uint32_t target = 0;     // the written mark the end waits for, once `armed`
  std::uint16_t status = 0;     // the answer's status
  bool armed = false;           // `target` taken (deliveries::written)
  bool waited = false;          // its "sending" step logged (not sent when written)
  std::uint8_t method_size = 0;
  std::uint8_t version_size = 0;
  std::uint8_t target_size = 0;
  char text[log::text_capacity]{}; // the fitted method, target and version, in that order

  // Copies the fitted fields; together they fit log::text_capacity (fitted_request's
  // contract), and anything past it is cut.
  void keep(std::string_view method, std::string_view where, std::string_view version) noexcept {
    std::size_t at = 0;
    const auto put = [&](std::string_view piece) {
      std::size_t n = 0;
      for (; n < piece.size() && at < sizeof text; ++n)
        text[at++] = piece[n];
      return static_cast<std::uint8_t>(n);
    };
    method_size = put(method);
    target_size = put(where);
    version_size = put(version);
  }
  [[nodiscard]] std::string_view method() const noexcept { return {text, method_size}; }
  [[nodiscard]] std::string_view target_text() const noexcept {
    return {text + method_size, target_size};
  }
  [[nodiscard]] std::string_view version() const noexcept {
    return {text + method_size + target_size, version_size};
  }
};

// One connection the event log follows (the header comment). Neither copied nor moved: a
// logged_handler and its transport's watch refer to it. Its owner (https_server's run_*)
// starts and ends its operation through the events and calls deliveries::closed before it
// or its transport goes.
class connection_watch {
public:
  connection_watch() noexcept = default;
  connection_watch(const connection_watch&) = delete;
  connection_watch& operator=(const connection_watch&) = delete;

  // Follows `transport`'s acknowledgments, when it offers a watch (watch_sends and
  // send_marks); it must outlive this or be forgotten first (forget).
  template <class Transport>
  void follow(Transport& transport) noexcept {
    if constexpr (requires(typename Transport::send_watch& w) {
                    transport.watch_sends(w);
                    transport.unwatch_sends(w);
                    transport.send_marks();
                  }) {
      using node_type = typename Transport::send_watch;
      static_assert(sizeof(node_type) <= node_bytes && alignof(node_type) <= alignof(void*),
                    "connection_watch::node_bytes holds the transport's watch");
      auto* node = ::new (static_cast<void*>(node_)) node_type{};
      node->context = this;
      node->changed = [](node_type& watch,
                         decltype(std::declval<Transport&>().send_marks()) now) noexcept {
        auto& self = *static_cast<connection_watch*>(watch.context);
        if (!now)
          self.watching_ = false; // the transport unset it: the connection is gone
        self.changed(marks_of(now));
      };
      transport_ = &transport;
      watch_ = [](connection_watch& self, bool on) noexcept {
        auto& t = *static_cast<Transport*>(self.transport_);
        auto& watch = *std::launder(reinterpret_cast<node_type*>(self.node_));
        if (on)
          t.watch_sends(watch);
        else
          t.unwatch_sends(watch);
      };
      marks_ = [](const void* t) noexcept -> std::optional<send_marks> {
        return marks_of(static_cast<const Transport*>(t)->send_marks());
      };
    }
  }
  // Stops following the transport (it closes): held ends are ended by closed().
  void forget() noexcept {
    watch(false);
    transport_ = nullptr;
    watch_ = nullptr;
    marks_ = nullptr;
  }
  // Its server tells when each response is written whole (deliveries::written: the HTTP/1.1
  // server's response_written hook); set by its owner before its first request.
  void responses_told() noexcept { told_ = true; }
  // Whether a request's end can wait for its response to be sent here: the transport is
  // followed and the server tells when each response is written.
  [[nodiscard]] bool holds() const noexcept { return marks_ != nullptr && told_; }
  // The transport's marks now; empty when it is closed or not followed.
  [[nodiscard]] std::optional<send_marks> marks() const noexcept {
    return marks_ != nullptr ? marks_(transport_) : std::nullopt;
  }

  operation_parts op{};       // the connection's operation (id 0: none); set by its owner
  std::uint32_t requests = 0; // requests started on it; counted by the events

private:
  template <class Events>
  friend class deliveries;
  // The transport's watch node: net::tcp_stream::send_watch's size on both pointer widths.
  static constexpr std::size_t node_bytes = 6 * sizeof(void*);
  using marks_fn = std::optional<send_marks> (*)(const void* transport) noexcept;
  using watch_fn = void (*)(connection_watch& self, bool on) noexcept;
  using changed_fn = void (*)(void* sink, connection_watch& conn,
                              std::optional<send_marks> now) noexcept;

  void watch(bool on) noexcept {
    if (watch_ == nullptr || watching_ == on)
      return;
    watching_ = on;
    watch_(*this, on);
  }
  void changed(std::optional<send_marks> now) noexcept {
    if (changed_ != nullptr)
      changed_(sink_, *this, now);
  }

  void* transport_ = nullptr;    // what follow() was given
  marks_fn marks_ = nullptr;     // reads its marks; null: not followed
  watch_fn watch_ = nullptr;     // sets or unsets the node on the transport
  changed_fn changed_ = nullptr; // the deliveries' handler of a change (set by hold)
  void* sink_ = nullptr;         // the deliveries changed_ is called with
  held_request* held_ = nullptr; // the ends it holds (newest first); deliveries' to change
  bool watching_ = false;        // the node is set on the transport
  bool told_ = false;            // responses_told()
  alignas(void*) std::byte node_[node_bytes]{}; // the transport's watch, built by follow()
};

// The held ends of every connection (the header comment). `Events` (host_events) logs each
// one's wait and ends it: `events.request_sending(held_request&)`,
// `events.request_delivered(const held_request&)`. Both on the host's core.
template <class Events>
class deliveries {
public:
  explicit deliveries(Events& events) noexcept : events_(&events) {}
  deliveries(const deliveries&) = delete;
  deliveries& operator=(const deliveries&) = delete;

  // A record for an end `conn` holds, linked to it until its response is written (written);
  // null when the connection's transport is closed or the pool refused (the caller ends the
  // request at once). The caller fills it.
  [[nodiscard]] held_request* hold(connection_watch& conn) noexcept {
    if (!conn.marks())
      return nullptr;
    pool_ptr<held_request> slot = pool_.acquire();
    if (!slot)
      return nullptr;
    held_request* record = slot.get();
    record->self = std::move(slot);
    record->next = conn.held_;
    conn.held_ = record;
    conn.sink_ = this;
    conn.changed_ = [](void* sink, connection_watch& c, std::optional<send_marks> marks) noexcept {
      static_cast<deliveries*>(sink)->changed(c, marks);
    };
    return record;
  }

  // `conn`'s server wrote a response whole: the held ends not armed take the written mark as
  // their target, then end if it is sent, else say they are sending and wait, the
  // connection's watch set.
  void written(connection_watch& conn) noexcept {
    const std::optional<send_marks> now = conn.marks();
    for (held_request* record = conn.held_; record != nullptr; record = record->next)
      if (!record->armed && now) {
        record->armed = true;
        record->target = now->written;
      }
    changed(conn, now);
    if (conn.held_ != nullptr)
      conn.watch(true);
  }

  // `conn` closes: its held ends end now, its watch is unset and it is forgotten.
  void closed(connection_watch& conn) noexcept {
    end_all(conn);
    conn.forget();
  }

  // What the transport's watch reports (public for the tests that drive it): the marks
  // after a change, or none when the connection is gone.
  void changed(connection_watch& conn, std::optional<send_marks> now) noexcept {
    if (!now)
      end_all(conn);
    else
      end_sent(conn, *now);
    if (conn.held_ == nullptr)
      conn.watch(false);
  }

  // Ends held now (records in use).
  [[nodiscard]] std::size_t held() const noexcept { return pool_.live(); }
  // Records the pool refused (requests ended at once).
  [[nodiscard]] std::uint64_t refusals() const noexcept { return pool_.stats().acquire_failures; }

private:
  // The armed ends whose target the sent mark reaches end; the other armed ones say they are
  // sending (once).
  void end_sent(connection_watch& conn, const send_marks& now) noexcept {
    held_request** link = &conn.held_;
    while (*link != nullptr) {
      held_request& record = **link;
      if (record.armed && mark_reached(now.sent, record.target)) {
        *link = record.next;
        finish(record);
        continue;
      }
      if (record.armed && !record.waited) {
        record.waited = true;
        events_->request_sending(record);
      }
      link = &record.next;
    }
  }
  void end_all(connection_watch& conn) noexcept {
    while (conn.held_ != nullptr) {
      held_request& record = *conn.held_;
      conn.held_ = record.next;
      finish(record);
    }
  }
  void finish(held_request& record) noexcept {
    events_->request_delivered(record);
    pool_ptr<held_request> slot = std::move(record.self);
    slot.reset();
  }

  Events* events_;
  object_pool<held_request> pool_; // the held ends' records, from pages on demand
};

} // namespace vtr::web_host
