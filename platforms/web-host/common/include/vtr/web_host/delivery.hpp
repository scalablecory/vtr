// The event log's connections, and the request ends that wait for their responses to be
// delivered (decision 0244, amendment A1): a server connection is an operation from its
// accept to its close, the parent of its handshake and of its requests, and a request
// answered on a transport that can tell when its bytes are acknowledged (the native stack's
// TCP: net::tcp_stream::send_marks) ends when the peer has acknowledged its response, not
// when the response was queued. Between the two its line says "sending". A transport that
// cannot tell (a Linux socket, whose kernel holds the acknowledgment) ends the request at
// once, when the handler's answer is queued.
//
//   connection_watch    one connection's record, in its task's frame (https_server's run_*):
//                       its operation, its requests' count, its transport's marks and the
//                       ends it holds. logged_handler reaches it through a copy of itself
//                       made for the connection (with_connection).
//   held_request        one held end: the request's operation and what its end repeats (the
//                       fitted request line and the status), from a page-backed pool.
//   deliveries<Events>  the event log's (host_events'): the pool, the connections that hold
//                       ends, and the task that watches them. While one holds an end the task
//                       reads their marks every poll_period; with none it waits on a signal,
//                       so an idle server takes no wakeup.
//
// When the response's bytes count as written: at the task's first look after the handler's
// answer, by then queued (a response written in one piece, as every buffered answer is). A
// response the send window still holds back at that look (larger than the window) counts
// what was written by then, so its end can come before its last bytes are acknowledged. On
// HTTP/2 the mark is the connection's: another stream's bytes queued after the answer delay
// its end, never advance it. A connection that closes ends its held requests then (their
// bytes leave with its FIN), and a pool that refuses a record ends the request at once.
// Everything runs on the host's core.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/log/record.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/hook_signal.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// A transport's sequence marks (net::tcp_stream::marks): the bytes written so far are
// acknowledged once `acknowledged` reaches this `written` (serial comparison, modulo 2^32).
struct send_marks {
  std::uint32_t written = 0;
  std::uint32_t acknowledged = 0;
};

// Whether mark `now` is at or past `target` (RFC 1982's serial comparison, as TCP's sequence
// numbers compare).
[[nodiscard]] constexpr bool mark_reached(std::uint32_t now, std::uint32_t target) noexcept {
  return static_cast<std::int32_t>(now - target) >= 0;
}

// One request end held until its response is acknowledged (the header comment). Owns its
// slot (`self`); deliveries gives it back.
struct held_request {
  pool_ptr<held_request> self;  // this record's slot, moved in after the acquire
  held_request* next = nullptr; // the connection's next held end (newest first)
  operation_parts op{};         // the request's operation
  io::ipv6_address peer{};      // the request's peer, as its end names it
  std::uint32_t target = 0;     // the written mark the end waits for, once `armed`
  std::uint16_t status = 0;     // the answer's status
  bool armed = false;           // `target` taken (deliveries' first look)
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
// logged_handler and the deliveries' list refer to it. Its owner (https_server's run_*)
// starts and ends its operation through the events and calls deliveries::closed before it
// goes.
class connection_watch {
public:
  connection_watch() noexcept = default;
  connection_watch(const connection_watch&) = delete;
  connection_watch& operator=(const connection_watch&) = delete;

  // Follows `transport`'s marks, when it gives them (send_marks()); it must outlive this or
  // be forgotten first (forget).
  template <class Transport>
  void follow(const Transport& transport) noexcept {
    if constexpr (requires { transport.send_marks(); }) {
      transport_ = &transport;
      marks_ = [](const void* t) noexcept -> std::optional<send_marks> {
        const auto got = static_cast<const Transport*>(t)->send_marks();
        if (!got)
          return std::nullopt;
        return send_marks{.written = got->written, .acknowledged = got->acknowledged};
      };
    }
  }
  // Stops following the transport (it closes): held ends are ended by closed().
  void forget() noexcept {
    transport_ = nullptr;
    marks_ = nullptr;
  }
  // Whether a request's end can wait for its response's acknowledgment here.
  [[nodiscard]] bool holds() const noexcept { return marks_ != nullptr; }
  // The transport's marks now; empty when it is closed or not followed.
  [[nodiscard]] std::optional<send_marks> marks() const noexcept {
    return marks_ != nullptr ? marks_(transport_) : std::nullopt;
  }

  operation_parts op{};       // the connection's operation (id 0: none); set by its owner
  std::uint32_t requests = 0; // requests started on it; counted by the events

private:
  template <class Events>
  friend class deliveries;
  using marks_fn = std::optional<send_marks> (*)(const void* transport) noexcept;
  const void* transport_ = nullptr;  // what follow() was given
  marks_fn marks_ = nullptr;         // reads its marks; null: not followed
  held_request* held_ = nullptr;     // the ends it holds (newest first); deliveries' to change
  connection_watch* next_ = nullptr; // the next connection in the deliveries' list
  bool listed_ = false;              // in the deliveries' list (while it holds an end)
};

// The held ends of every connection (the header comment). `Events` (host_events) ends each:
// `events.request_delivered(held_request&)`. Both on the host's core.
template <class Events>
class deliveries {
public:
  // How often the marks are read while an end is held: the end's instant is late by at most
  // this.
  static constexpr time::duration poll_period = time::milliseconds(4);

  explicit deliveries(Events& events) noexcept : events_(&events) {}
  deliveries(const deliveries&) = delete;
  deliveries& operator=(const deliveries&) = delete;

  // A record for an end `conn` holds, linked to it; null when the pool refused (the caller
  // ends the request at once). The caller fills it.
  [[nodiscard]] held_request* hold(connection_watch& conn) noexcept {
    pool_ptr<held_request> slot = pool_.acquire();
    if (!slot)
      return nullptr;
    held_request* record = slot.get();
    record->self = std::move(slot);
    record->next = conn.held_;
    conn.held_ = record;
    if (!conn.listed_) {
      conn.listed_ = true;
      conn.next_ = listed_;
      listed_ = &conn;
    }
    woken_.notify();
    return record;
  }

  // `conn` closes: its held ends end now, and it leaves the list.
  void closed(connection_watch& conn) noexcept {
    end_all(conn);
    unlist(conn);
    conn.forget();
  }

  // Ends held at once when their marks show the response acknowledged, until `stop`.
  template <io::timer_service Timers>
  vtr::task<void> run(Timers& timers, io::cancel_token stop) {
    while (!stop.requested()) {
      if (listed_ == nullptr) {
        co_await woken_.wait(timers, stop);
        continue;
      }
      co_await io::pause_until(timers, timers.now() + poll_period, stop);
      look();
    }
  }

  // Ends whose responses are acknowledged now, and marks the new ones' targets (run's look;
  // public for the tests that drive it without a timer).
  void look() noexcept {
    connection_watch** link = &listed_;
    while (*link != nullptr) {
      connection_watch& conn = **link;
      const std::optional<send_marks> now = conn.marks();
      if (!now)
        end_all(conn);
      else
        end_delivered(conn, *now);
      if (conn.held_ == nullptr) {
        conn.listed_ = false;
        *link = conn.next_;
      } else {
        link = &conn.next_;
      }
    }
  }

  // Ends held now (records in use).
  [[nodiscard]] std::size_t held() const noexcept { return pool_.live(); }
  // Records the pool refused (requests ended at once).
  [[nodiscard]] std::uint64_t refusals() const noexcept { return pool_.stats().acquire_failures; }

private:
  void end_delivered(connection_watch& conn, const send_marks& now) noexcept {
    held_request** link = &conn.held_;
    while (*link != nullptr) {
      held_request& record = **link;
      if (!record.armed) {
        record.armed = true;
        record.target = now.written;
      }
      if (mark_reached(now.acknowledged, record.target)) {
        *link = record.next;
        finish(record);
      } else {
        link = &record.next;
      }
    }
  }
  void end_all(connection_watch& conn) noexcept {
    while (conn.held_ != nullptr) {
      held_request& record = *conn.held_;
      conn.held_ = record.next;
      finish(record);
    }
  }
  void unlist(connection_watch& conn) noexcept {
    if (!conn.listed_)
      return;
    for (connection_watch** link = &listed_; *link != nullptr; link = &(*link)->next_)
      if (*link == &conn) {
        *link = conn.next_;
        break;
      }
    conn.listed_ = false;
  }
  void finish(held_request& record) noexcept {
    events_->request_delivered(record);
    pool_ptr<held_request> slot = std::move(record.self);
    slot.reset();
  }

  Events* events_;
  object_pool<held_request> pool_;     // the held ends' records, from pages on demand
  connection_watch* listed_ = nullptr; // connections holding an end; changed by hold and look
  hook_signal woken_;                  // ends run's wait when an end is held
};

} // namespace vtr::web_host
