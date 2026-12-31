// The event log's connections, and the request ends that wait for their responses to go out
// (decision 0244, amendment A1): a server connection is an operation from its accept to its
// close, the parent of its handshake and of its requests, and a request answered on a
// transport that can tell when its bytes are handed to the device (the native stack's TCP:
// net::tcp_stream::send_marks) ends when the last byte of its response is, not when the
// handler's answer is queued in the stream. One that waits for that (a send window or
// congestion window full, the device's queue full) says "sending" meanwhile; one that only
// waits for the end of the stack's turn, or for the next answer to join it, says nothing. A
// transport that cannot tell (a Linux socket, whose kernel holds its queue) ends the request
// at once, when the answer is written.
//
//   connection_watch    one connection's record, in its task's frame (https_server's run_*):
//                       its operation, its requests' count, its transport's marks and the
//                       ends it holds. logged_handler reaches it through a copy of itself
//                       made for the connection (with_connection).
//   held_request        one held end: the request's operation and what its end repeats (the
//                       fitted request line and the status), from a page-backed pool.
//   deliveries<Events>  the event log's (host_events'): the pool and the ends' bookkeeping.
//
// Which bytes are the response's: the HTTP/1.1 server tells when it has written a response whole
// (http::connection's response_written hook, through logged_handler), and the end's target is the
// transport's written mark then. The marks are read at once, and again each time that the stack
// has done something with that connection: while it holds an end, a coroutine of the connection's
// own waits for that (net::tcp_stream::changed). So the end comes at the stack's next poll after
// the frame that carries the target's byte, at the same time on the stack's clock; an answer costs
// a few looks at its own connection, however many others wait, and the stack itself holds nothing
// for it (a program without the event log links none of this). Only connections whose server tells
// (connection_watch::responses_told: HTTP/1.1, over TCP or TLS, and HTTP/2) hold ends. HTTP/2
// interleaves its streams' bytes, so its server tells each stream's id, at its handler's call and
// after the flush that carried its last frame (http2's server.hpp, "Told"): the held end with that
// stream (held_request::stream) alone takes the written mark then. A connection that closes ends
// its held requests then, and a refused record or coroutine ends the request at once. Over TLS the
// server's write puts the response in the TLS stream, not yet in TCP: the stream's pump hook
// (tls_pump_marks) places the end of the records that seal its last byte in the transport's byte
// stream, and once that seal is made the end's target is that place's TCP sequence number, which
// the sent mark reaches only after the transport took them. A seal takes all the plaintext held, so
// a response sealed with the start of the next (pipelined, or another HTTP/2 stream's frames) ends
// when that seal's records have gone: late by at most what the seal held after it (`plain`,
// tls_plain_size), never early.
//
// The acknowledgment: a sent end stays held until the peer acknowledges its target's byte (the
// transport's acknowledged mark), and then its operation gets one more record, a progress after
// its end ("acked at" the time since the request's start: events.request_acked). A connection that
// closes first gives none, nor does a transport that isn't followed so (HTTP/3's; a Linux socket,
// whose kernel takes the acknowledgments). Everything runs on the host's core.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// A transport's sequence marks (net::tcp_stream::marks): the bytes written so far are sent
// once `sent` reaches this `written`, acknowledged once `acknowledged` does (serial
// comparison, modulo 2^32).
struct send_marks {
  std::uint32_t written = 0;
  std::uint32_t sent = 0;
  std::uint32_t acknowledged = 0;
  bool held = false; // what is unsent waits only for more to be written or for the turn's end
};

// What a connection's send waits on now (connection_watch::send_wait, from a transport with
// send_wait(): net::tcp_stream's, decision 0244 amendment A4): the peer's window when it is
// closed, else acknowledgments; `until` the deadline of the timer armed for it (the persist or
// the retransmission timer), time::instant::max() when none is.
struct send_wait {
  bool window_closed = false;
  time::instant until = time::instant::max();
  bool resumed = false; // the wait's end: the transport sent more of the response
};
// The end of a wait told before (an HTTP/2 window's, h2_waits.hpp).
struct wait_resumed {};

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
  return send_marks{.written = got->written,
                    .sent = got->sent,
                    .acknowledged = got->acknowledged,
                    .held = got->held};
}

// The TLS stream's pump hook (tls::stream_state's `Hook`) of an HTTPS connection the event log
// follows: it counts the plaintext sealed into records, the place in the transport's byte stream
// where the last seal's records end, and the bytes the transport has taken, and tells the
// connection after each seal and each pump write (connection_watch::follow_tls sets `moved`). The
// written plaintext up to a seal's end is in the transport once `taken` reaches that seal's place;
// TCP carries the TLS stream's bytes alone, so that place is a TCP sequence number too: the written
// mark plus what is still to take. An HTTPS host without the event log uses tls::no_pump_hook.
//
// It also follows the stream's reads (tls::read_wait, decision 0244 amendment A4) and tells `waits`
// once per wait: the peer's flights once a handshake (the handshake's operation has no record
// between its start and its end that would take the wait away, and one deadline bounds them all),
// the rest of a record once when a read first stops inside one, and that wait's end at the next
// read that starts at a record's boundary. A bulk upload whose reads keep ending inside records
// tells one wait and its end, not one per record; a read waiting for the next record is idle, not a
// wait.
struct tls_pump_marks {
  // What `waits` is told.
  enum class read_told : std::uint8_t { flight, record, record_over };
  // What `moved` is told: records were sealed, or the transport took some of them.
  enum class pump_step : std::uint8_t { sealed, taken };
  std::uint64_t plain_sealed = 0; // plaintext sealed so far
  std::uint64_t last_place = 0;   // where the last seal's records end, counted as `taken`
  std::uint64_t taken = 0;        // bytes the transport took from the stream's `out` so far
  void (*moved)(void* ctx, pump_step step) noexcept = nullptr; // after each; null: nobody
  void* ctx = nullptr;                                         // the connection_watch
  void (*waits)(void* ctx, read_told what) noexcept = nullptr; // the reads' waits; null: nobody
  void* wait_ctx = nullptr;                                    // its argument (run_tls's)
  bool flight_told = false;                                    // the peer's flights told
  bool record_told = false; // a record's rest told, its end not yet

  void sealed(std::size_t plaintext, std::size_t queued) noexcept {
    plain_sealed += plaintext;
    last_place = taken + queued;
    if (moved != nullptr)
      moved(ctx, pump_step::sealed);
  }
  void written(std::size_t bytes) noexcept {
    taken += bytes;
    if (moved != nullptr)
      moved(ctx, pump_step::taken);
  }
  // `Wait` is tls::read_wait: a template, so this header needs no tls.
  template <class Wait>
  void reading(const Wait& wait) noexcept {
    using on = decltype(wait.what);
    if (waits == nullptr)
      return;
    if (wait.what == on::peer_flight) {
      if (!flight_told) {
        flight_told = true;
        waits(wait_ctx, read_told::flight);
      }
    } else if (wait.what == on::record_rest) {
      if (!record_told) {
        record_told = true;
        waits(wait_ctx, read_told::record);
      }
    } else if (record_told) {
      record_told = false;
      waits(wait_ctx, read_told::record_over);
    }
  }
};

// One request end held until its response is sent (the header comment). Owns its slot
// (`self`); deliveries gives it back. Its states: held (no flag), sealing (written to a TLS
// stream that has not sealed its last byte: `plain_target`), armed (`target`; from either).
struct held_request {
  pool_ptr<held_request> self;    // this record's slot, moved in after the acquire
  held_request* next = nullptr;   // the connection's next held end (newest first)
  operation_parts op{};           // the request's operation
  io::ipv6_address peer{};        // the request's peer, as its end names it
  std::uint64_t plain_target = 0; // the TLS plaintext count its last byte ends, if sealing
  std::uint32_t target = 0;       // the written mark the end waits for, once `armed`
  std::uint32_t stream = 0;       // its HTTP/2 stream, which arms it alone; 0: HTTP/1.1's
  std::uint16_t status = 0;       // the answer's status
  bool armed = false;             // `target` taken (deliveries::written)
  bool sealing = false;           // written to TLS, its last byte not yet sealed
  bool waited = false;            // its "sending" step logged (not sent when written)
  bool send_waiting = false;      // its send wait told, its end not yet (deliveries::resumes)
  bool wait_window = false;       // that wait is for the peer's window (else acknowledgments)
  std::uint32_t wait_sent = 0;    // the sent mark when that wait was told
  std::uint8_t method_size = 0;
  std::uint8_t version_size = 0;
  std::uint8_t target_size = 0;
  // The fitted fields' room: log::text_capacity, which event_log.hpp asserts it is, so this
  // header (every HTTPS host includes it) needs no log.
  static constexpr std::size_t text_capacity = 64;
  char text[text_capacity]{}; // the fitted method, target and version, in that order

  // Copies the fitted fields; together they fit text_capacity (fitted_request's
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

// What a host's receive loop calls after each frame its stack took: the host keeps it (a
// function-local static, a twin's network) for as long as the loop runs, and passes `ref` to
// net::receive_loop.
struct input_tap {
  void (*fn)(void* sink) noexcept = nullptr; // deliveries' check; null: nothing waits
  void* sink = nullptr;                      // the deliveries
  void operator()() const noexcept {
    if (fn != nullptr)
      fn(sink);
  }
  // A receive loop's `after` over a tap that outlives the loop, read at each frame.
  struct ref {
    const input_tap* tap;
    void operator()() const noexcept { (*tap)(); }
  };
};

// One connection the event log follows (the header comment). Neither copied nor moved: a
// logged_handler and the coroutine that waits refer to it. Its owner (https_server's run_*)
// starts and ends its operation through the events and calls deliveries::closed before it
// or its transport goes.
class connection_watch {
public:
  connection_watch() noexcept = default;
  connection_watch(const connection_watch&) = delete;
  connection_watch& operator=(const connection_watch&) = delete;
  ~connection_watch() { stop(); }

  // Follows `transport`'s marks, when it offers them and a wait for their changes (send_marks
  // and changed: net::tcp_stream); it must outlive this or be forgotten first (forget).
  template <class Transport>
  void follow(Transport& transport) noexcept {
    send_wait_ = nullptr; // a slot reused for a transport that does not say
    if constexpr (requires {
                    transport.send_marks();
                    transport.changed();
                  }) {
      transport_ = &transport;
      marks_ = [](const void* t) noexcept -> std::optional<send_marks> {
        return marks_of(static_cast<const Transport*>(t)->send_marks());
      };
      looks_on_ = &looks_on<Transport>;
      if constexpr (requires { transport.send_wait(); })
        send_wait_ = [](const void* t) noexcept -> std::optional<send_wait> {
          const auto now = static_cast<const Transport*>(t)->send_wait();
          if (!now)
            return std::nullopt;
          return send_wait{.window_closed = now->window == 0, .until = now->until};
        };
    }
  }
  // Follows a transport whose bytes count as sent once its server tells them written: an
  // HTTP/3 connection, whose server tells a stream's response written when QUIC handed the
  // packet carrying its FIN to the socket (h3_handshakes.hpp). A held end then ends when it
  // is told, and nothing waits.
  void follow_told() noexcept {
    transport_ = this;
    marks_ = [](const void* /*transport*/) noexcept -> std::optional<send_marks> {
      return send_marks{};
    };
    looks_on_ = nullptr;
    send_wait_ = nullptr; // `transport_` is this: an earlier follow()'s reader would misread it
  }
  // Follows a TLS stream's transport as follow() does, and the stream's pump (its hook a
  // tls_pump_marks): a response written to the stream counts as written to the transport
  // only once the pump has written its records (deliveries::written). `state` must outlive
  // this or be forgotten first.
  template <class State>
  void follow_tls(State& state) noexcept {
    follow(state.transport());
    tls_ = &state.hook();
    tls_state_ = &state;
    tls_held_ = [](const void* s) noexcept -> std::uint64_t {
      return static_cast<const State*>(s)->held_plaintext();
    };
    tls_->ctx = this;
    tls_->moved = [](void* conn, tls_pump_marks::pump_step step) noexcept {
      auto& self = *static_cast<connection_watch*>(conn);
      if (self.look_ != nullptr)
        (void)self.look_(self.sink_, self,
                         step == tls_pump_marks::pump_step::sealed ? news::sealed : news::changed);
    };
  }
  // Stops following the transport (it closes): held ends are ended by closed().
  void forget() noexcept {
    transport_ = nullptr;
    marks_ = nullptr;
    if (tls_ != nullptr)
      tls_->moved = nullptr; // the pump may still seal before the stream goes
    tls_ = nullptr;
  }
  // Its server tells when each response is written whole (deliveries::written: the HTTP/1.1
  // and HTTP/2 servers' response_written hooks); set by its owner before its first request.
  void responses_told() noexcept { told_ = true; }
  // Whether a request's end can wait for its response to be sent here: the transport is
  // followed and the server tells when each response is written.
  [[nodiscard]] bool holds() const noexcept { return marks_ != nullptr && told_; }
  // The transport's marks now; empty when it is closed or not followed.
  [[nodiscard]] std::optional<send_marks> marks() const noexcept {
    return marks_ != nullptr ? marks_(transport_) : std::nullopt;
  }
  // What its send waits on now; empty when it is closed, not followed, or the transport does
  // not say (an io_uring socket, HTTP/3).
  [[nodiscard]] std::optional<send_wait> waits_on() const noexcept {
    return send_wait_ != nullptr && marks_ != nullptr ? send_wait_(transport_) : std::nullopt;
  }

  operation_parts op{};       // the connection's operation (id 0: none); set by its owner
  std::uint32_t requests = 0; // requests started on it; counted by the events
  bool secure = false;        // on the HTTPS port; set by the events when it starts

private:
  template <class Events>
  friend class deliveries;
  using marks_fn = std::optional<send_marks> (*)(const void* transport) noexcept;
  using send_wait_fn = std::optional<send_wait> (*)(const void* transport) noexcept;
  using held_fn = std::uint64_t (*)(const void* state) noexcept;
  // Why deliveries look at its ends again: its TLS pump sealed records; its transport took some
  // or the stack did something with the connection (changed); the transport is closed.
  enum class news : std::uint8_t { sealed, changed, closed };
  using look_fn = bool (*)(void* sink, connection_watch& conn, news why) noexcept;
  using looks_on_fn = task<void> (*)(connection_watch& conn);

  // The plaintext written to the TLS stream so far but not yet sealed.
  [[nodiscard]] std::uint64_t tls_held() const noexcept { return tls_held_(tls_state_); }

  // While `conn` holds an end: looks again each time that the stack did something with its
  // connection. One frame for each connection with an answer on its way, and none for the others.
  template <class Transport>
  static task<void> looks_on(connection_watch& conn) {
    bool holds = true;
    while (holds) {
      const bool open = co_await static_cast<const Transport*>(conn.transport_)->changed();
      holds = conn.look_(conn.sink_, conn, open ? news::changed : news::closed);
    }
    conn.looking_ = nullptr; // the frame goes by itself after this
    conn.waits_ = false;
  }
  // The coroutine above, made and not begun, if it isn't there: false when there is no memory
  // for it. True for a transport that has no changes to wait for. Not inlined: a handler in a
  // coroutine fails on Windows (decision 0210 item 9).
  [[gnu::noinline]] bool ready() noexcept {
    if (looks_on_ == nullptr || looking_)
      return true;
    try {
      looking_ = make_detached(looks_on_(*this));
    } catch (const vtr::out_of_space&) { // its frame was refused, as the starter's below
    }
    return looking_ != nullptr;
  }
  void begin() noexcept {
    if (looking_ && !std::exchange(waits_, true))
      looking_.resume();
  }
  void stop() noexcept {
    if (looking_)
      std::exchange(looking_, nullptr).destroy(); // its wait lets go of the stack
    waits_ = false;
  }

  void* transport_ = nullptr;         // what follow() was given
  marks_fn marks_ = nullptr;          // reads its marks; null: not followed
  send_wait_fn send_wait_ = nullptr;  // reads what its send waits on; null: the transport can't
  looks_on_fn looks_on_ = nullptr;    // looks_on for its type; null: it only tells (follow_told)
  std::coroutine_handle<> looking_{}; // looks_on's frame; null: no end is held
  held_request* held_ = nullptr;      // the ends it holds (newest first); deliveries' to change
  held_request* acking_ = nullptr;    // the sent ends awaiting their acknowledgment; likewise
  tls_pump_marks* tls_ = nullptr;     // follow_tls's stream's hook; null: not TLS, or forgotten
  const void* tls_state_ = nullptr;   // that stream's state, which tls_held_ reads
  held_fn tls_held_ = nullptr;        // its held_plaintext()
  look_fn look_ = nullptr;            // deliveries' look, set by hold() with sink_
  void* sink_ = nullptr;              // the deliveries holding ends here
  bool told_ = false;                 // responses_told()
  bool waits_ = false;                // looking_ was begun
};

// The held ends of every connection (the header comment). `Events` (host_events) logs each
// one's wait and ends it: `events.request_sending(held_request&)`,
// `events.request_delivered(const held_request&, connection_watch&)` (the connection it was
// held on), and on a transport with changes `events.request_acked(const held_request&)`. All on
// the host's core.
template <class Events>
class deliveries {
public:
  explicit deliveries(Events& events) noexcept : events_(&events) {}
  deliveries(const deliveries&) = delete;
  deliveries& operator=(const deliveries&) = delete;

  // A record for an end `conn` holds, linked to it until its response is written (written;
  // an HTTP/2 request's, `stream`'s); null when the connection's transport is closed or there
  // is no memory for it or for the connection's coroutine, and the caller ends the request at
  // once. The caller fills the rest.
  [[nodiscard]] held_request* hold(connection_watch& conn, std::uint32_t stream = 0) noexcept {
    if (!conn.marks())
      return nullptr;
    pool_ptr<held_request> slot = pool_.acquire();
    if (!slot)
      return nullptr;
    if (!conn.ready()) {
      ++unfollowed_;
      return nullptr;
    }
    held_request* record = slot.get();
    record->self = std::move(slot);
    record->stream = stream;
    record->next = conn.held_;
    conn.held_ = record;
    conn.sink_ = this;
    conn.look_ = [](void* sink, connection_watch& changed, connection_watch::news why) noexcept {
      return static_cast<deliveries*>(sink)->look(changed, why);
    };
    return record;
  }
  // The end `conn` holds for HTTP/2 stream `stream` whose response is not yet written
  // (unarmed, not sealing), or null: one that waits for flow-control window.
  [[nodiscard]] held_request* holding(const connection_watch& conn,
                                      std::uint32_t stream) const noexcept {
    for (held_request* record = conn.held_; record != nullptr; record = record->next)
      if (record->stream == stream && !record->armed && !record->sealing)
        return record;
    return nullptr;
  }

  // `conn`'s server wrote a response whole: the held ends not armed take the written mark as
  // their target, then end if it is sent, else wait for `conn`'s changes, and say that they are
  // sending when more than the turn's end is missing.
  void written(connection_watch& conn) noexcept { arm(conn, false, 0); }
  // `conn`'s HTTP/2 server wrote stream `stream`'s response whole (its END_STREAM flushed):
  // its held end, alone, takes the written mark as above.
  void written(connection_watch& conn, std::uint32_t stream) noexcept { arm(conn, true, stream); }
  // `conn`'s HTTP/3 server sent its packets: each held end not armed whose stream
  // `went(stream)` says has its FIN sent takes the written mark as above.
  template <class Went>
  void written_if(connection_watch& conn, Went went) noexcept {
    arm_if<false>(conn, went);
  }

  // `conn` closes: its held ends end now, those awaiting an acknowledgment get none, and it is
  // forgotten.
  void closed(connection_watch& conn) noexcept {
    conn.stop();
    end_all(conn);
    unacked(conn);
    conn.forget();
  }

  // Ends held now (records in use).
  [[nodiscard]] std::size_t held() const noexcept { return pool_.live(); }
  // Requests ended at once since there was no memory to hold their end.
  [[nodiscard]] std::uint64_t refusals() const noexcept {
    return pool_.stats().acquire_failures + unfollowed_;
  }

private:
  // Looks at `conn`'s ends again; whether it still holds one.
  bool look(connection_watch& conn, connection_watch::news why) noexcept {
    return look(conn, why == connection_watch::news::closed ? std::nullopt : conn.marks(), why);
  }
  // As that, with its marks (none: its transport is closed).
  bool look(connection_watch& conn, const std::optional<send_marks>& now,
            connection_watch::news why) noexcept {
    using news = connection_watch::news;
    if (!now) {
      end_all(conn);
      unacked(conn);
    } else if (why == news::sealed) { // not in the transport yet, so none can end now
      for (held_request* record = conn.held_; record != nullptr; record = record->next)
        if (record->sealing)
          place_tls(conn, *record, *now);
    } else {
      end_sent(conn, *now);
      end_acked(conn, *now);
    }
    return conn.held_ != nullptr || conn.acking_ != nullptr;
  }
  // written's: the held ends not armed (`one`: only `stream`'s) take the written mark.
  void arm(connection_watch& conn, bool one, std::uint32_t stream) noexcept {
    arm_if<true>(conn, [one, stream](std::uint32_t held) { return !one || held == stream; });
  }
  // The held ends not armed for which `went(stream)` holds take the written mark. With `Tls`
  // (the HTTP/1.1 and HTTP/2 servers', which may run over TLS: connection_watch::follow_tls),
  // a TLS connection's response's last byte is the plaintext written so far: it is armed
  // once the pump has sealed it (place_tls), at the TCP sequence number where that seal's
  // records end, and says it is sending meanwhile.
  template <bool Tls, class Went>
  void arm_if(connection_watch& conn, Went went) noexcept {
    const std::optional<send_marks> now = conn.marks();
    for (held_request* record = conn.held_; record != nullptr; record = record->next) {
      if (record->armed || record->sealing || !now || !went(record->stream))
        continue;
      if constexpr (Tls) {
        if (conn.tls_ != nullptr) {
          // Held plaintext ends after the sealed; none held, it ends in the last seal.
          record->sealing = true;
          record->plain_target = conn.tls_->plain_sealed + conn.tls_held();
          place_tls(conn, *record, *now);
          if (!record->armed)
            say_sending(*record, nullptr); // the pump holds it, not the transport
          continue;
        }
      }
      record->armed = true;
      record->target = now->written;
    }
    if (look(conn, now, connection_watch::news::changed))
      conn.begin();
  }

  // The armed ends whose target the sent mark reaches end. The other armed ones say that they
  // are sending (once), but for what waits only for more to be written or for the turn's end,
  // and tell when a wait that they told is over.
  void end_sent(connection_watch& conn, const send_marks& now) noexcept {
    held_request** link = &conn.held_;
    while (*link != nullptr) {
      held_request& record = **link;
      if (record.armed && mark_reached(now.sent, record.target)) {
        *link = record.next;
        finish(record, conn);
        continue;
      }
      const bool only_held = now.held && mark_reached(now.written, record.target);
      if (record.armed && (record.waited || !only_held))
        say_sending(record, &conn, now);
      link = &record.next;
    }
  }
  // The sent ends whose target the acknowledged mark reaches are acknowledged.
  void end_acked(connection_watch& conn, const send_marks& now) noexcept {
    held_request** link = &conn.acking_;
    while (*link != nullptr) {
      held_request& record = **link;
      if (!mark_reached(now.acknowledged, record.target)) {
        link = &record.next;
        continue;
      }
      *link = record.next;
      events_->request_acked(record);
      give_back(record);
    }
  }
  // A sealing TLS end is armed once the pump has sealed its last byte, its target the TCP
  // sequence number where the last seal's records end: `now`'s written mark plus what the
  // transport has still to take of them (none past them: the last seal ends `out`). TCP
  // carries the TLS stream's bytes alone, so the place is one sequence number before TCP
  // holds it, and the sent mark cannot reach it sooner.
  static void place_tls(const connection_watch& conn, held_request& record,
                        const send_marks& now) noexcept {
    const tls_pump_marks& pump = *conn.tls_;
    if (pump.plain_sealed < record.plain_target)
      return;
    record.sealing = false;
    record.armed = true;
    record.target = now.written + static_cast<std::uint32_t>(pump.last_place - pump.taken);
  }
  // `record`'s "sending" step, once, and then what its send waits on, where the events write
  // it and the transport of `holder` says (connection_watch::waits_on); that wait ends, once,
  // at the first later look that `resumes` says ends it (`now`: `holder`'s marks). `holder`:
  // the connection whose transport holds the response's unsent bytes; null when they wait
  // elsewhere (a TLS pump yet to seal them).
  void say_sending(held_request& record, const connection_watch* holder,
                   const send_marks& now = {}) noexcept {
    if constexpr (requires(const send_wait& wait) {
                    events_->request_send_waiting(record, wait);
                  }) {
      if (record.send_waiting && resumes(record, holder, now)) {
        record.send_waiting = false;
        events_->request_send_waiting(record, send_wait{.resumed = true});
      }
    }
    if (record.waited)
      return;
    record.waited = true;
    events_->request_sending(record);
    if constexpr (requires(const send_wait& wait) { events_->request_send_waiting(record, wait); })
      if (holder != nullptr)
        if (const std::optional<send_wait> wait = holder->waits_on()) {
          events_->request_send_waiting(record, *wait);
          record.send_waiting = true;
          record.wait_window = wait->window_closed;
          record.wait_sent = now.sent;
        }
  }
  // Whether `record`'s told send wait is over at this look: a wait for the peer's window when
  // the transport no longer says the window is closed (a zero-window probe moves the sent
  // mark by a byte while the window stays shut); a wait for acknowledgments once the sent
  // mark has moved past where it was told (the acknowledgments let more out).
  static bool resumes(const held_request& record, const connection_watch* holder,
                      const send_marks& now) noexcept {
    if (holder == nullptr)
      return false;
    if (record.wait_window) {
      const std::optional<send_wait> wait = holder->waits_on();
      return !wait || !wait->window_closed;
    }
    return now.sent != record.wait_sent;
  }
  // Its connection closed: every held end ends, none waiting for an acknowledgment.
  void end_all(connection_watch& conn) noexcept {
    while (conn.held_ != nullptr) {
      held_request& record = *conn.held_;
      conn.held_ = record.next;
      events_->request_delivered(record, conn);
      give_back(record);
    }
  }
  // `record`'s response is sent: it ends. On a connection with changes to wait for, it waits
  // for its acknowledgment in `conn.acking_`.
  void finish(held_request& record, connection_watch& conn) noexcept {
    events_->request_delivered(record, conn);
    if (conn.looks_on_ != nullptr) {
      record.next = conn.acking_;
      conn.acking_ = &record;
      return;
    }
    give_back(record);
  }
  static void give_back(held_request& record) noexcept {
    pool_ptr<held_request> slot = std::move(record.self);
    slot.reset();
  }
  // `conn`'s ends awaiting their acknowledgment get none (it closed).
  void unacked(connection_watch& conn) noexcept {
    while (conn.acking_ != nullptr) {
      held_request& record = *conn.acking_;
      conn.acking_ = record.next;
      give_back(record);
    }
  }

  Events* events_;
  object_pool<held_request> pool_; // the held ends' records, from pages on demand
  std::uint64_t unfollowed_ = 0;   // ends not held, since their connection's coroutine was refused
};

} // namespace vtr::web_host
